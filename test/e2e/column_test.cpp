#include <catch2/catch_amalgamated.hpp>

#include <sqlite3.h>

#include <format>
#include <string>
#include <string_view>

#include "e2e/extension.hpp"
#include "sqlextpp/testing/db.hpp"

namespace {

constexpr std::string_view kColumn =
    R"(smolqlite_column('t', 'x', '{"group":"g","order":"o"}'))";

}  // namespace

TEST_CASE(
    "smolqlite_column runs from its own SELECT, leaving an enclosing "
    "transaction open") {
  const bool enclosed = GENERATE(false, true);
  CAPTURE(enclosed);
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  db.Exec("CREATE TABLE t (g NOT NULL, o INTEGER NOT NULL, x, UNIQUE (g, o))");
  if (enclosed) {
    db.Exec("BEGIN");
  }

  CHECK(db.Eval(kColumn) == "NULL");
  CHECK((sqlite3_get_autocommit(db.Get()) != 0) == !enclosed);
}

TEST_CASE("smolqlite_column refuses to run anywhere but its own SELECT") {
  const auto [setup, sql,
              message] = GENERATE(table<std::string, std::string, std::string>({
      {"", std::format("INSERT INTO sink SELECT {}", kColumn),
       std::format("cannot invoke smolqlite_column while a write is in "
                   "progress (INSERT INTO sink SELECT {}); call it from "
                   "its own SELECT",
                   kColumn)},
      {std::format("CREATE VIEW v AS SELECT {}", kColumn), "SELECT * FROM v",
       "unsafe use of smolqlite_column()"},
      {std::format("CREATE TRIGGER tr AFTER INSERT ON t BEGIN SELECT {}; END",
                   kColumn),
       "INSERT INTO t VALUES (1)", "unsafe use of smolqlite_column()"},
  }));
  CAPTURE(sql);
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  db.Exec("CREATE TABLE t (x); CREATE TABLE sink (x)");
  if (!setup.empty()) {
    db.Exec(setup.c_str());
  }

  CHECK_THROWS_WITH(db.Exec(sql.c_str()), message);
}

TEST_CASE("smolqlite_column refuses to run with triggers disabled") {
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  db.Exec("CREATE TABLE t (x)");
  REQUIRE(sqlite3_db_config(db.Get(), SQLITE_DBCONFIG_ENABLE_TRIGGER, 0,
                            nullptr) == SQLITE_OK);

  CHECK_THROWS_WITH(db.Eval(kColumn),
                    "SQLITE_DBCONFIG_ENABLE_TRIGGER is not enabled on this "
                    "database. cannot proceed.");
}

TEST_CASE("smolqlite_column reports invalid options to SQL") {
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  CHECK_THROWS_WITH(db.Eval("smolqlite_column('t', 'x', '{}')"),
                    R"(invalid value for smolqlite_column(options_json): )"
                    R"(missing key "group")");
}
