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
