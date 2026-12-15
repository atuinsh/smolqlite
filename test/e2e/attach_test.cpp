#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

#include "sqlutils/db.hpp"

namespace {

using smolqlite::sqlutils::Db;

constexpr Db::Tier kPackAll = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

constexpr std::string_view kRowsSql = R"(
INSERT INTO {0} (grp, ord, body)
VALUES ('g', 1, printf('{1} 1 %.64c', 'x')),
       ('g', 2, printf('{1} 2 %.64c', 'x')))";

constexpr std::string_view kBodiesSql =
    "(SELECT group_concat(substr(body, 1, 3), ',' ORDER BY ord) FROM {})";

enum class Main : std::uint8_t { kPlain, kMerged };

void MergePacked(const Db& db, std::string_view table, std::string_view tag) {
  db.CreateTable(table);
  db.Exec(std::format(kRowsSql, table, tag).c_str());
  db.Merge(table, {kPackAll});
  db.Service();
  REQUIRE(db.Int(std::format("SELECT count(*) FROM {} WHERE body_inline IS x''",
                             table)) == 2);
}

[[nodiscard]] auto Bodies(const Db& db, std::string_view table) -> std::string {
  return db.Eval(std::format(kBodiesSql, table));
}

}  // namespace

TEST_CASE("a merged table in an attached database reads its own chunks") {
  const Main main = GENERATE(Main::kPlain, Main::kMerged);
  CAPTURE(main);
  const Db main_db{"file:/attach_own_main?vfs=memdb"};
  if (main != Main::kPlain) {
    MergePacked(main_db, "t", "a");
  }

  const Db attached{"file:/attach_own_b?vfs=memdb"};
  MergePacked(attached, "t", "b");
  REQUIRE(attached.Int("SELECT id FROM _smolqlite_config") == 1);
  const Db reader{"file:/attach_own_main?vfs=memdb"};
  reader.Exec("ATTACH 'file:/attach_own_b?vfs=memdb' AS b");

  CHECK(Bodies(reader, "b.t") == "'b 1,b 2'");
  if (main != Main::kPlain) {
    CHECK(reader.Eval("(SELECT group_concat(substr(m.body, 1, 3) || '/' || "
                      "substr(o.body, 1, 3), ',' ORDER BY ord) "
                      "FROM main.t AS m JOIN b.t AS o USING (grp, ord))") ==
          "'a 1/b 1,a 2/b 2'");
  }
}

TEST_CASE(
    "a copy attached beside its database fails to read instead of "
    "guessing which one a row is in") {
  const std::string table = GENERATE("main.t", "c.t");
  CAPTURE(table);
  const Db db{"file:/attach_copy_main?vfs=memdb"};
  MergePacked(db, "t", "a");
  const Db copy{"file:/attach_copy?vfs=memdb"};
  db.Exec("VACUUM INTO 'file:/attach_copy?vfs=memdb'");
  db.Exec("ATTACH 'file:/attach_copy?vfs=memdb' AS c");
  const std::int64_t uid = db.Int("SELECT uid FROM main._smolqlite_config");
  REQUIRE(db.Int("SELECT uid FROM c._smolqlite_config") == uid);

  CHECK_THROWS_WITH(
      Bodies(db, table),
      std::format(R"(databases ["main", "c"] all hold _smolqlite_config id 1 )"
                  "with uid {}; detach all but one",
                  uid));
  db.Exec("DETACH c");
  CHECK(Bodies(db, "t") == "'a 1,a 2'");
}

TEST_CASE(
    "a copy restored into an attached database fails to read instead of "
    "reading its source") {
  const bool named = GENERATE(false, true);
  CAPTURE(named);
  const auto path =
      std::filesystem::temp_directory_path() / "smolqlite_attach_restore.db";
  const std::string target =
      named ? path.string() : "file:/attach_restore_c?vfs=memdb";
  std::filesystem::remove(path);
  {
    const Db db{"file:/attach_restore_main?vfs=memdb"};
    MergePacked(db, "t", "a");
    db.Exec(std::format("ATTACH '{}' AS c", target).c_str());
    REQUIRE(Bodies(db, "t") == "'a 1,a 2'");

    db.Exec(std::format("VACUUM INTO '{}'", target).c_str());

    CHECK_THROWS_WITH(
        Bodies(db, "c.t"),
        std::format(
            R"(databases ["main", "c"] all hold _smolqlite_config id 1 )"
            "with uid {}; detach all but one",
            db.Int("SELECT uid FROM main._smolqlite_config")));
  }

  std::filesystem::remove(path);
}

TEST_CASE(
    "a copy that replaces an attached file fails to read instead of reading "
    "its source") {
  const auto directory = std::filesystem::temp_directory_path();
  const auto path = directory / "smolqlite_attach_replaced.db";
  const auto copy_path = directory / "smolqlite_attach_replaced_copy.db";
  std::filesystem::remove(path);
  std::filesystem::remove(copy_path);
  {
    const Db plain{path.string().c_str()};
    plain.Exec("CREATE TABLE x (y)");
  }

  {
    const Db db;
    MergePacked(db, "t", "a");
    db.Exec(std::format("VACUUM INTO '{}'", copy_path.string()).c_str());
    db.Exec(std::format("ATTACH '{}' AS b", path.string()).c_str());
    REQUIRE(Bodies(db, "main.t") == "'a 1,a 2'");
    db.Exec("DETACH b");

    std::filesystem::rename(copy_path, path);
    db.Exec(std::format("ATTACH '{}' AS b", path.string()).c_str());

    CHECK_THROWS_WITH(
        Bodies(db, "b.t"),
        std::format(
            R"(databases ["main", "b"] all hold _smolqlite_config id 1 )"
            "with uid {}; detach all but one",
            db.Int("SELECT uid FROM main._smolqlite_config")));
  }

  std::filesystem::remove(path);
}

TEST_CASE("a read whose uid no database holds fails instead of reading main") {
  const bool attached = GENERATE(false, true);
  CAPTURE(attached);
  const Db db;
  MergePacked(db, "t", "a");
  if (attached) {
    db.Exec("ATTACH ':memory:' AS b");
  }

  const std::int64_t uid = db.Int("SELECT uid FROM _smolqlite_config") + 1;

  CHECK_THROWS_WITH(
      db.Eval(std::format("_smolqlite_read(1, x'', 'g', 1, {})", uid)),
      std::format("no database holds _smolqlite_config id 1 with uid {}", uid));
}

TEST_CASE(
    "a read with a database attached fails for a config id that no database "
    "holds") {
  const Db db;
  MergePacked(db, "t", "a");
  db.Exec("ATTACH ':memory:' AS b");
  const std::int64_t uid = db.Int("SELECT uid FROM _smolqlite_config");

  CHECK_THROWS_WITH(
      db.Eval(std::format("_smolqlite_read(2, x'', 'g', 1, {})", uid)),
      std::format("no database holds _smolqlite_config id 2 with uid {}", uid));
}

TEST_CASE(
    "a statement that changes the config id under one uid fails instead of "
    "reading the first id's chunks") {
  const Db db;
  MergePacked(db, "t", "a");
  MergePacked(db, "u", "u");
  db.Exec("ATTACH ':memory:' AS b");
  const std::int64_t uid =
      db.Int("SELECT uid FROM _smolqlite_config WHERE id = 1");

  CHECK_THROWS_WITH(
      db.Eval(std::format("(SELECT group_concat(_smolqlite_read(column1, x'', "
                          "'g', 1, {})) FROM (VALUES (1), (2)))",
                          uid)),
      std::format("no database holds _smolqlite_config id 2 with uid {}", uid));
}

TEST_CASE("attached databases that swap names each read their own chunks") {
  const Db first{"file:/attach_swap_x?vfs=memdb"};
  MergePacked(first, "t", "x");
  const Db second{"file:/attach_swap_y?vfs=memdb"};
  MergePacked(second, "t", "y");
  const Db reader;
  reader.Exec(
      "ATTACH 'file:/attach_swap_x?vfs=memdb' AS p;"
      "ATTACH 'file:/attach_swap_y?vfs=memdb' AS q");
  REQUIRE(Bodies(reader, "p.t") == "'x 1,x 2'");
  REQUIRE(Bodies(reader, "q.t") == "'y 1,y 2'");

  reader.Exec(
      "DETACH p; DETACH q;"
      "ATTACH 'file:/attach_swap_y?vfs=memdb' AS p;"
      "ATTACH 'file:/attach_swap_x?vfs=memdb' AS q");
  CHECK(Bodies(reader, "p.t") == "'y 1,y 2'");
  CHECK(Bodies(reader, "q.t") == "'x 1,x 2'");
}
