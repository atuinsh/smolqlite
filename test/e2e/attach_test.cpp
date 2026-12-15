#include <catch2/catch_amalgamated.hpp>

#include <chrono>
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

constexpr std::string_view kAttachedDb =
    "smolqlite can't read packed values when another database is attached; "
    "detach every attached database first";

void Merge(const Db& db, std::string_view table, std::string_view tag) {
  db.CreateTable(table);
  db.Exec(std::format(kRowsSql, table, tag).c_str());
  db.Merge(table, {kPackAll});
}

void MergePacked(const Db& db, std::string_view table, std::string_view tag) {
  Merge(db, table, tag);
  db.Service();
  REQUIRE(db.Int(std::format("SELECT count(*) FROM {} WHERE body_inline IS x''",
                             table)) == 2);
}

[[nodiscard]] auto Bodies(const Db& db, std::string_view table) -> std::string {
  return db.Eval(std::format(kBodiesSql, table));
}

}  // namespace

TEST_CASE("a packed read fails when another database is attached") {
  const auto table = GENERATE(as<std::string_view>{}, "main.t", "b.t");
  CAPTURE(table);
  const Db main{"file:/attach_fails_main?vfs=memdb"};
  MergePacked(main, "t", "a");
  const Db attached{"file:/attach_fails_b?vfs=memdb"};
  MergePacked(attached, "t", "b");
  main.Exec("ATTACH 'file:/attach_fails_b?vfs=memdb' AS b");

  CHECK_THROWS_WITH(Bodies(main, table), std::string{kAttachedDb});
}

TEST_CASE("an unpacked read works when another database is attached") {
  const Db db;
  Merge(db, "t", "a");
  db.Exec("ATTACH ':memory:' AS b");

  CHECK(Bodies(db, "t") == "'a 1,a 2'");
}

TEST_CASE("a packed read works again once the other database is detached") {
  const Db db;
  MergePacked(db, "t", "a");
  db.Exec("ATTACH ':memory:' AS b");
  REQUIRE_THROWS_WITH(Bodies(db, "t"), std::string{kAttachedDb});

  db.Exec("DETACH b");

  CHECK(Bodies(db, "t") == "'a 1,a 2'");
}

TEST_CASE(
    "smolqlite_column and smolqlite_service fail when another database "
    "is attached") {
  const std::string function =
      GENERATE("smolqlite_column", "smolqlite_service");
  CAPTURE(function);
  const Db db;
  db.CreateTable("t");
  db.Exec("ATTACH ':memory:' AS b");

  CHECK_THROWS_WITH(
      function == "smolqlite_column" ? db.Merge("t", {kPackAll}) : db.Service(),
      std::format("cannot invoke {} when another database is attached; "
                  "detach every attached database first",
                  function));
}
