#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/schema.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

SQLITE_EXTENSION_INIT3

namespace {

auto ReadTable(const sqlextpp::testing::Db& db, std::string_view table)
    -> sqlextpp::TableSchema {
  auto schema =
      sqlextpp::TableSchema::FromDb(sqlextpp::Sqlite3{db.Get()}, "main", table);
  if (!schema.has_value()) {
    throw std::runtime_error{std::format("no table {}", table)};
  }

  return *std::move(schema);
}

auto Kinds(const sqlextpp::TableSchema& schema)
    -> std::vector<sqlextpp::ColumnKind> {
  return schema.Columns | std::views::transform(&sqlextpp::ColumnSchema::Kind) |
         std::ranges::to<std::vector>();
}

auto Collations(const sqlextpp::TableSchema& schema)
    -> std::vector<std::optional<std::string>> {
  return schema.Columns |
         std::views::transform(&sqlextpp::ColumnSchema::Collation) |
         std::ranges::to<std::vector>();
}

}  // namespace

TEST_CASE("TableSchema::FromDb finds nothing for a missing table") {
  const sqlextpp::testing::Db db;
  CHECK_FALSE(
      sqlextpp::TableSchema::FromDb(sqlextpp::Sqlite3{db.Get()}, "main", "t")
          .has_value());
}

TEST_CASE(
    "TableSchema::FromDb throws when an authorizer hides a table's type") {
  const sqlextpp::testing::Db db;
  db.Exec("CREATE TABLE t (x)");
  const auto hide_type = [](void* /*data*/, int action, const char* /*table*/,
                            const char* column, const char* /*database*/,
                            const char* /*trigger*/) -> int {
    return action == SQLITE_READ && std::string_view{column} == "type"
               ? SQLITE_IGNORE
               : SQLITE_OK;
  };
  REQUIRE(sqlite3_set_authorizer(db.Get(), hide_type, nullptr) == SQLITE_OK);
  CHECK_THROWS_AS(ReadTable(db, "t"), sqlextpp::exception::UnknownPragmaValue);
}

TEST_CASE("TableSchema::FromDb reads ordinary and generated columns") {
  const sqlextpp::testing::Db db;
  db.Exec("CREATE TABLE t (x, v AS (x + 1) VIRTUAL, s AS (x * 2) STORED)");
  CHECK(Kinds(ReadTable(db, "t")) ==
        std::vector{
            sqlextpp::ColumnKind::kOrdinary,
            sqlextpp::ColumnKind::kGeneratedVirtual,
            sqlextpp::ColumnKind::kGeneratedStored,
        });
}

TEST_CASE("TableSchema::FromDb reads which constraint made each index") {
  const auto [origin, columns] =
      GENERATE(table<sqlextpp::IndexOrigin, std::vector<std::size_t>>({
          {sqlextpp::IndexOrigin::kCreateIndex, {2}},
          {sqlextpp::IndexOrigin::kUnique, {2}},
          {sqlextpp::IndexOrigin::kPrimaryKey, {0, 1}},
      }));
  const sqlextpp::testing::Db db;
  db.Exec(
      "CREATE TABLE t (a, b, c UNIQUE, PRIMARY KEY (a, b));"
      "CREATE INDEX t_c ON t (c)");
  const auto schema = ReadTable(db, "t");

  const auto index =
      std::ranges::find(schema.Indexes, origin, &sqlextpp::IndexSchema::Origin);
  REQUIRE(index != schema.Indexes.end());
  CHECK(std::ranges::equal(index->Keys, columns, {},
                           [](const sqlextpp::IndexKey& key) -> std::size_t {
                             return key.Column.value().Value;
                           }));
}

TEST_CASE("TableSchema::FromDb reads collations of a table's columns only") {
  const sqlextpp::testing::Db db;
  db.Exec(
      "CREATE TABLE t (b, n COLLATE NOCASE);"
      "CREATE VIEW v AS SELECT b, n FROM t");
  const auto table = ReadTable(db, "t");
  const auto view = ReadTable(db, "v");

  CHECK(table.Kind == sqlextpp::TableKind::kTable);
  CHECK(Collations(table) ==
        std::vector<std::optional<std::string>>{"BINARY", "NOCASE"});
  CHECK(view.Kind == sqlextpp::TableKind::kView);
  CHECK(Collations(view) ==
        std::vector<std::optional<std::string>>{std::nullopt, std::nullopt});
}

TEST_CASE("TableSchema::RowidAlias is the column that aliases the rowid") {
  const auto [sql, alias] =
      GENERATE(table<const char*, std::optional<std::string_view>>({
          {"CREATE TABLE t (id INTEGER PRIMARY KEY, x)", "id"},
          {"CREATE TABLE t (id INTEGER, x, PRIMARY KEY (id DESC))", "id"},
          {"CREATE TABLE t (id INTEGER PRIMARY KEY DESC, x)", std::nullopt},
          {"CREATE TABLE t (id INT PRIMARY KEY, x)", std::nullopt},
          {"CREATE TABLE t (a INTEGER, b INTEGER, PRIMARY KEY (a, b))",
           std::nullopt},
          {"CREATE TABLE t (id INTEGER PRIMARY KEY, x) WITHOUT ROWID",
           std::nullopt},
          {"CREATE TABLE t (x)", std::nullopt},
          {"CREATE VIEW t AS SELECT 1 AS id", std::nullopt},
      }));
  CAPTURE(sql);
  const sqlextpp::testing::Db db;
  db.Exec(sql);
  const auto schema = ReadTable(db, "t");

  const auto found = schema.RowidAlias();
  const auto name =
      found ? std::optional<std::string_view>{found->get().Name} : std::nullopt;
  CHECK(name == alias);
}

TEST_CASE(
    "TableSchema::EnforcesUnique holds when the rowid or a unique index keeps "
    "the columns unique") {
  const auto [columns, unique] =
      GENERATE(table<std::vector<std::string_view>, bool>({
          {{"id"}, true},
          {{"a"}, true},
          {{"a", "b"}, true},
          {{"b"}, false},
          {{"b", "c"}, true},
          {{"ci"}, true},
          {{"cr"}, true},
          {{"n"}, false},
          {{"p"}, false},
          {{"e"}, false},
      }));
  const sqlextpp::testing::Db db;
  db.Exec(
      "CREATE TABLE t ("
      "  id INTEGER PRIMARY KEY, a UNIQUE, b, c, ci, cr, n COLLATE NOCASE, p, e"
      ");"
      "CREATE UNIQUE INDEX t_bc ON t (b, c);"
      "CREATE UNIQUE INDEX t_ci ON t (ci COLLATE NOCASE);"
      "CREATE UNIQUE INDEX t_cr ON t (cr COLLATE RTRIM);"
      "CREATE UNIQUE INDEX t_n ON t (n COLLATE BINARY);"
      "CREATE UNIQUE INDEX t_p ON t (p) WHERE p > 0;"
      "CREATE UNIQUE INDEX t_e ON t (lower(e))");
  const auto schema = ReadTable(db, "t");
  const auto indices =
      columns |
      std::views::transform(
          [&schema](std::string_view name) -> sqlextpp::ColumnIdx {
            return schema.Column(name).value().get().Idx;
          }) |
      std::ranges::to<std::vector>();

  CHECK(schema.EnforcesUnique(indices) == unique);
}

TEST_CASE(
    "DatabaseSchema::Changed reports objects whose SQL changed under the same "
    "schema, type and name") {
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  db.Exec(R"(ATTACH ':memory:' AS "we""ird";)"
          "CREATE TABLE kept (x);"
          "CREATE TABLE altered (x);"
          "CREATE TABLE dropped (x);"
          R"(CREATE TABLE "we""ird".altered (x);)");
  const auto before = sqlextpp::DatabaseSchema::FromDb(sqlite);
  db.Exec(
      "ALTER TABLE main.altered ADD COLUMN y;"
      "DROP TABLE dropped;"
      "CREATE TABLE added (x);"
      R"(DROP TABLE "we""ird".altered;)"
      R"(CREATE VIEW "we""ird".altered AS SELECT 1;)");
  const auto after = sqlextpp::DatabaseSchema::FromDb(sqlite);

  const auto changes = before.Changed(after);

  REQUIRE(changes.size() == 1);
  CHECK(changes[0].Before.Schema == "main");
  CHECK(changes[0].Before.Name == "altered");
  CHECK(changes[0].Before.Sql == "CREATE TABLE altered (x)");
  CHECK(changes[0].After.Sql == "CREATE TABLE altered (x, y)");
}

TEST_CASE("PragmaName uses the table_list spelling for each kind") {
  using sqlextpp::TableKind;
  CHECK(sqlextpp::PragmaName(TableKind::kTable) == "table");
  CHECK(sqlextpp::PragmaName(TableKind::kView) == "view");
  CHECK(sqlextpp::PragmaName(TableKind::kVirtual) == "virtual");
  CHECK(sqlextpp::PragmaName(TableKind::kShadow) == "shadow");
}
