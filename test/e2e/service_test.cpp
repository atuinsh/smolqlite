#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <chrono>
#include <string>
#include <string_view>

#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

}  // namespace

TEST_CASE("a write to a database another connection is writing fails busy") {
  const std::string sql =
      GENERATE("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, 'x')",
               "SELECT smolqlite_service(0)");
  CAPTURE(sql);
  const smolqlite::sqlutils::Db db{"file:/service_test?vfs=memdb"};
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  const smolqlite::sqlutils::Db writer{"file:/service_test?vfs=memdb"};
  writer.Exec("BEGIN IMMEDIATE");

  CHECK_THROWS_WITH(db.Exec(sql.c_str()), "database is locked");
  CHECK(sqlite3_errcode(db.Get()) == SQLITE_BUSY);
}

TEST_CASE(
    "smolqlite_service packs rows another connection wrote since it ran") {
  const smolqlite::sqlutils::Db db{"file:/service_settled_test?vfs=memdb"};
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, 'first')");
  db.Service();
  const smolqlite::sqlutils::Db writer{"file:/service_settled_test?vfs=memdb"};
  writer.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('h', 1, 'second')");

  db.Service();
  CHECK(db.Eval("(SELECT count(*) FROM t WHERE body_inline IS NOT x'')") ==
        "0");
}

TEST_CASE("smolqlite_service resumes an interrupted pass without new writes") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES "
      "('a', 1, 'first'), ('b', 1, 'second')");

  db.Exec("SELECT smolqlite_service(0)");
  REQUIRE(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 1);

  db.Service();
  CHECK(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 2);
}

TEST_CASE("smolqlite_service packs again after its pass is rolled back") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, 'kept')");
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('h', 1, 'deleted')");
  db.Service();
  db.Exec("DELETE FROM t WHERE grp = 'h'");
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('k', 1, 'loose')");
  db.Exec("BEGIN");
  db.Service();
  db.Exec("ROLLBACK");

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM t WHERE grp = 'k')") == "X''");
}
