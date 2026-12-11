#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <chrono>
#include <string>
#include <string_view>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    std::chrono::milliseconds{0}, 4096, 1};

}  // namespace

TEST_CASE("smolqlite_service prepares the chunk insert once across groups") {
  int inserts = 0;
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES "
      "('a', 1, zeroblob(4096)), ('a', 2, printf('%.64c', 's')), (x'61', 1, "
      "printf('%.64c', 't'))");
  db.Merge("t", {kPackAll});

  // SQLite calls the authorizer when it compiles a statement.
  const auto count = [](void* data, int action, const char* table, const char*,
                        const char*, const char*) -> int {
    if (action == SQLITE_INSERT && table != nullptr &&
        std::string_view{table} == "_smolqlite_1_chunks") {
      ++*static_cast<int*>(data);
    }
    return SQLITE_OK;
  };
  REQUIRE(sqlite3_set_authorizer(db.Get(), count, &inserts) == SQLITE_OK);
  db.Service();
  REQUIRE(sqlite3_set_authorizer(db.Get(), nullptr, nullptr) == SQLITE_OK);

  CHECK(inserts == 1);
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 3);
  CHECK(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 3);
  CHECK(
      db.Int(
          "SELECT body IS zeroblob(4096) FROM t WHERE grp = 'a' AND ord = 1") ==
      1);
  CHECK(db.Eval("(SELECT body = printf('%.64c', 's') FROM t WHERE grp = 'a' "
                "AND ord = 2)") == "1");
  CHECK(db.Eval(
            "(SELECT body = printf('%.64c', 't') FROM t WHERE grp = x'61')") ==
        "1");
}

TEST_CASE("smolqlite_service prepares the chunk delete once across groups") {
  int deletes = 0;
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES "
      "('a', 1, printf('%.64c', 'f')), ('b', 1, printf('%.64c', 's')), ('c', "
      "1, printf('%.64c', 't'))");
  db.Merge("t",
           {kPackAll, {std::chrono::days{1}, kPackAll.ChunkSizeBytes(), 1}});
  db.Service();
  db.Exec(
      "UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - 86400000;"
      "UPDATE _smolqlite_1_chunks SET idle_since_ms = idle_since_ms - "
      "86400000");

  const auto count = [](void* data, int action, const char* table, const char*,
                        const char*, const char*) -> int {
    if (action == SQLITE_DELETE && table != nullptr &&
        std::string_view{table} == "_smolqlite_1_chunks") {
      ++*static_cast<int*>(data);
    }
    return SQLITE_OK;
  };
  REQUIRE(sqlite3_set_authorizer(db.Get(), count, &deletes) == SQLITE_OK);
  db.Service();
  REQUIRE(sqlite3_set_authorizer(db.Get(), nullptr, nullptr) == SQLITE_OK);

  CHECK(deletes == 1);
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_chunks WHERE tier = 1") == 3);
  CHECK(db.Eval("(SELECT group_concat(body, ' ' ORDER BY grp) = "
                "printf('%.64c', 'f') || ' ' || printf('%.64c', 's') || ' ' || "
                "printf('%.64c', 't') FROM t)") == "1");
}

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
  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, printf('%.64c', "
      "'f'))");
  db.Service();
  const smolqlite::sqlutils::Db writer{"file:/service_settled_test?vfs=memdb"};
  writer.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('h', 1, printf('%.64c', "
      "'s'))");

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
      "('a', 1, printf('%.64c', 'f')), ('b', 1, printf('%.64c', 's'))");

  db.Exec("SELECT smolqlite_service(0)");
  REQUIRE(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 1);

  db.Service();
  CHECK(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 2);
}

TEST_CASE("smolqlite_service packs again after its pass is rolled back") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, printf('%.64c', "
      "'k'))");
  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('h', 1, printf('%.64c', "
      "'d'))");
  db.Service();
  db.Exec("DELETE FROM t WHERE grp = 'h'");
  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('k', 1, printf('%.64c', "
      "'l'))");
  db.Exec("BEGIN");
  db.Service();
  db.Exec("ROLLBACK");

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM t WHERE grp = 'k')") == "X''");
}
