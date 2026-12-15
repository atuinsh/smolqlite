#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <format>
#include <string>
#include <string_view>
#include <tuple>

#include "sqlutils/db.hpp"

namespace {

constexpr std::string_view kColumn =
    R"(smolqlite_column('t', 'x', '{"group":"g","order":"o"}'))";

constexpr std::string_view kUniqueBody =
    "body is UNIQUE which is not supported";

constexpr std::string_view kReferencingBody =
    "body references parent, which packing breaks, since every packed row "
    "holds x''";

}  // namespace

TEST_CASE(
    "smolqlite_column runs from its own SELECT, leaving an enclosing "
    "transaction open") {
  const bool enclosed = GENERATE(false, true);
  CAPTURE(enclosed);
  const smolqlite::sqlutils::Db db;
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
  const smolqlite::sqlutils::Db db;
  db.Exec("CREATE TABLE t (x); CREATE TABLE sink (x)");
  if (!setup.empty()) {
    db.Exec(setup.c_str());
  }

  CHECK_THROWS_WITH(db.Exec(sql.c_str()), message);
}

TEST_CASE("smolqlite_column refuses to run with triggers disabled") {
  const smolqlite::sqlutils::Db db;
  db.Exec("CREATE TABLE t (x)");
  REQUIRE(sqlite3_db_config(db.Get(), SQLITE_DBCONFIG_ENABLE_TRIGGER, 0,
                            nullptr) == SQLITE_OK);

  CHECK_THROWS_WITH(db.Eval(kColumn),
                    "SQLITE_DBCONFIG_ENABLE_TRIGGER is not enabled on this "
                    "database. cannot proceed.");
}

TEST_CASE("smolqlite_column reports invalid options to SQL") {
  const smolqlite::sqlutils::Db db;
  CHECK_THROWS_WITH(db.Eval("smolqlite_column('t', 'x', '{}')"),
                    R"(invalid value for smolqlite_column(options_json): )"
                    R"(missing key "group")");
}

TEST_CASE("smolqlite_column rejects the merged column as the idle counter") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  CHECK_THROWS_WITH(
      db.Eval(R"(smolqlite_column('t', 'body',)"
              R"('{"group":"grp","order":"ord","counter":"body"}'))"),
      "cannot merge a column of t: counter cannot be body, the merged column");
}

TEST_CASE(
    "smolqlite_column refuses a body under a UNIQUE or REFERENCES "
    "constraint") {
  const auto [declaration, reason] =
      GENERATE(table<std::string, std::string_view>({
          {"body UNIQUE", kUniqueBody},
          {"body, UNIQUE (grp, body)", kUniqueBody},
          {"body REFERENCES parent (x)", kReferencingBody},
          {"body, FOREIGN KEY (body) REFERENCES parent (x)", kReferencingBody},
      }));
  CAPTURE(declaration);
  const smolqlite::sqlutils::Db db;
  db.Exec("PRAGMA foreign_keys = ON");
  db.Exec("CREATE TABLE parent (x PRIMARY KEY); INSERT INTO parent VALUES (1)");
  db.Exec(std::format("CREATE TABLE t (grp NOT NULL, ord INTEGER NOT NULL, "
                      "{}, UNIQUE (grp, ord))",
                      declaration)
              .c_str());
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, 1), ('g', 2, NULL)");

  CHECK_THROWS_WITH(
      db.Eval(
          R"(smolqlite_column('t', 'body', '{"group":"grp","order":"ord"}'))"),
      std::format("cannot merge a column of t: {}", reason));
}

TEST_CASE(
    "smolqlite_column refuses tables whose name starts with _smolqlite_ in "
    "any case") {
  const auto [name, column, options, reported] =
      GENERATE(table<std::string, std::string, std::string, std::string>({
          {"_smolqlite_config", "options", R"({"group":"tbl","order":"id"})",
           "_smolqlite_config"},
          {"_SMOLQLITE_CONFIG", "options", R"({"group":"tbl","order":"id"})",
           "_smolqlite_config"},
          {"_smolqlite_1_chunks", "data",
           R"({"group":"grp","order":"first_ord"})", "_smolqlite_1_chunks"},
          {"_Smolqlite_t", "body", R"({"group":"grp","order":"ord"})",
           "_Smolqlite_t"},
      }));
  CAPTURE(name);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.CreateTable("_Smolqlite_t");
  db.Exec(
      R"(SELECT smolqlite_column('t', 'body', '{"group":"grp","order":"ord"}'))");

  CHECK_THROWS_WITH(
      db.Eval(std::format("smolqlite_column('{}', '{}', '{}')", name, column,
                          options)),
      std::format("cannot merge a column of {}: the _smolqlite_ prefix is "
                  "reserved for smolqlite's own tables",
                  reported));
}
