#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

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

constexpr const char* kDropUidsSql = R"(
PRAGMA writable_schema = ON;
UPDATE sqlite_schema
   SET sql = replace(sql, format(', %d))', (SELECT uid FROM _smolqlite_config
                                            WHERE tbl = name)), '))')
 WHERE type = 'table' AND name IN (SELECT tbl FROM _smolqlite_config);
PRAGMA writable_schema = OFF;
ALTER TABLE _smolqlite_config DROP COLUMN uid;)";

enum class Main : std::uint8_t { kPlain, kMerged, kMergedBeforeUids };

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
  const Main main =
      GENERATE(Main::kPlain, Main::kMerged, Main::kMergedBeforeUids);
  CAPTURE(main);
  const Db main_db{"file:/attach_own_main?vfs=memdb"};
  if (main != Main::kPlain) {
    MergePacked(main_db, "t", "a");
  }

  if (main == Main::kMergedBeforeUids) {
    main_db.Exec(kDropUidsSql);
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
    "an attached merged table from before uids fails instead of reading "
    "main's chunks") {
  const Db main_db{"file:/attach_legacy_main?vfs=memdb"};
  MergePacked(main_db, "t", "a");
  const Db attached{"file:/attach_legacy_b?vfs=memdb"};
  MergePacked(attached, "t", "b");
  MergePacked(attached, "u", "b");
  attached.Exec(kDropUidsSql);
  main_db.Exec("ATTACH 'file:/attach_legacy_b?vfs=memdb' AS b");
  CHECK_THROWS_WITH(Bodies(main_db, "b.u"),
                    R"("main"._smolqlite_config has no id 2)");

  MergePacked(main_db, "u", "a");

  const auto [table, config_id] =
      GENERATE(std::pair{"b.t", 1}, std::pair{"b.u", 2});
  CAPTURE(table);
  const std::int64_t uid = main_db.Int(std::format(
      "SELECT uid FROM main._smolqlite_config WHERE id = {}", config_id));
  CHECK_THROWS_WITH(
      Bodies(main_db, table),
      std::format("this merged table predates uids, so it reads "
                  "_smolqlite_config id {} from main, but main's has uid {} "
                  "and belongs to another table; open the table's database as "
                  "main to read it",
                  config_id, uid));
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

TEST_CASE(
    "a database merged before uids reads as main and merges new columns with "
    "uids") {
  const Db builder{"file:/attach_before_uids?vfs=memdb"};
  MergePacked(builder, "t", "a");
  builder.Exec(kDropUidsSql);
  const Db db{"file:/attach_before_uids?vfs=memdb"};
  REQUIRE(db.Int("SELECT instr(sql, '_smolqlite_read(1, \"body_inline\", "
                 "\"grp\", \"ord\"))') > 0 FROM sqlite_schema "
                 "WHERE name = 't'") == 1);
  REQUIRE(Bodies(db, "t") == "'a 1,a 2'");

  MergePacked(db, "u", "u");

  CHECK(Bodies(db, "t") == "'a 1,a 2'");
  CHECK(Bodies(db, "u") == "'u 1,u 2'");
  CHECK(db.Eval("(SELECT group_concat(tbl || ':' || (uid IS NULL), ',' "
                "ORDER BY id) FROM _smolqlite_config)") == "'t:1,u:0'");
}
