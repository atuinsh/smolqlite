#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

SQLITE_EXTENSION_INIT3

namespace {

constexpr double kReal = 1.5;
constexpr std::array kBlob{std::byte{0x00}, std::byte{0xff}};

template <typename T>
auto As(const std::optional<sqlextpp::AnyValue>& value) -> std::optional<T> {
  return value.transform(
      [](const sqlextpp::AnyValue& any) -> T { return std::get<T>(any); });
}

auto CountSelects(void* selects, int action, const char* /*arg1*/,
                  const char* /*arg2*/, const char* /*database*/,
                  const char* /*trigger*/) -> int {
  if (action == SQLITE_SELECT) {
    ++*static_cast<std::int64_t*>(selects);
  }

  return SQLITE_OK;
}

template <typename T>
concept Opens = requires(sqlextpp::Query& query, T&& value) {
  query.Open(std::forward<T>(value));
};

}  // namespace

TEST_CASE("Query::Open borrows a temporary only if it owns no bound bytes") {
  STATIC_CHECK(Opens<const std::string&>);
  STATIC_CHECK(Opens<std::int64_t>);
  STATIC_CHECK(Opens<double>);
  STATIC_CHECK(Opens<const char*>);
  STATIC_CHECK(Opens<std::string_view>);
  STATIC_CHECK(Opens<std::span<const std::byte>>);
  STATIC_CHECK(Opens<sqlextpp::AnyValue>);
  STATIC_CHECK_FALSE(Opens<std::string>);
  STATIC_CHECK_FALSE(Opens<std::array<std::byte, 1>>);
}

TEST_CASE("Query::Open runs a query again without preparing it again") {
  const sqlextpp::testing::Db db;
  db.Exec(
      "CREATE TABLE t (g, o, UNIQUE (g, o));"
      "INSERT INTO t VALUES (5, 10), (6, 20), (6, 30)");
  std::int64_t selects = 0;
  sqlite3_set_authorizer(db.Get(), &CountSelects, &selects);
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare(
      "SELECT o FROM t WHERE g = ?1 ORDER BY o");
  const auto first = [&query](std::int64_t group) -> std::int64_t {
    auto rows = query.Open(group);
    REQUIRE(rows.Step());
    return rows.Int(0);
  };

  CHECK(first(5) == 10);
  CHECK(first(6) == 20);
  CHECK(selects == 1);
}

TEST_CASE("Query::Open throws unless it gets one value per parameter") {
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT ?1 + ?2");

  CHECK_THROWS_AS(query.Open(std::int64_t{1}),
                  sqlextpp::exception::ParameterCount);
  CHECK_THROWS_AS(query.Open(std::int64_t{1}, std::int64_t{2}, std::int64_t{3}),
                  sqlextpp::exception::ParameterCount);
  auto rows = query.Open(std::int64_t{1}, std::int64_t{2});
  REQUIRE(rows.Step());
  CHECK(rows.Int(0) == 3);
}

TEST_CASE("closing a cursor releases its borrowed text and blob bindings") {
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT ?1, ?2");
  const std::string text{"borrowed"};
  REQUIRE(query.Open(text, kBlob).Step());

  auto* const statement = sqlite3_next_stmt(db.Get(), nullptr);
  REQUIRE(statement != nullptr);
  const std::unique_ptr<char, decltype(sqlite3_free)> sql{
      sqlite3_expanded_sql(statement), sqlite3_free};
  REQUIRE(sql != nullptr);
  CHECK(std::string_view{sql.get()} == "SELECT NULL, NULL");
}

TEST_CASE("Query::Open throws while a cursor of the query is open") {
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT 1");

  {
    const auto rows = query.Open();
    CHECK_THROWS_AS(query.Open(), sqlextpp::exception::CursorOpen);
  }

  CHECK(query.Open().Step());
}

TEST_CASE("a Cursor closed before its last row releases its query") {
  const sqlextpp::testing::Db db;
  db.Exec("CREATE TABLE t (x); INSERT INTO t VALUES (1), (2)");
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT x FROM t");

  REQUIRE(query.Open().Step());

  CHECK_NOTHROW(db.Exec("DROP TABLE t"));
}

TEST_CASE("Query::Open binds each value as its SQL type, empty ones included") {
  const auto [value, quoted] =
      GENERATE(table<sqlextpp::AnyValue, std::string_view>({
          {std::int64_t{1}, "1"},
          {kReal, "1.5"},
          {std::string_view{"a"}, "'a'"},
          {std::string_view{}, "''"},
          {std::span<const std::byte>{kBlob}, "X'00FF'"},
          {std::span<const std::byte>{}, "X''"},
      }));
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT quote(?1)");
  auto rows = query.Open(value);
  REQUIRE(rows.Step());
  CHECK(rows.Text(0) == quoted);
}

TEST_CASE("Cursor::Any reads each column as its storage class") {
  const sqlextpp::testing::Db db;
  auto query =
      sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT 1, 1.5, 'a', X'00FF'");
  auto rows = query.Open();
  REQUIRE(rows.Step());
  CHECK(As<std::int64_t>(rows.Any(0)) == 1);
  CHECK(As<double>(rows.Any(1)) == kReal);
  CHECK(As<std::string_view>(rows.Any(2)) == "a");
  CHECK(std::ranges::equal(As<std::span<const std::byte>>(rows.Any(3))
                               .value_or(std::span<const std::byte>{}),
                           kBlob));
}

TEST_CASE("a Cursor reads a NULL column as no value") {
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT NULL");
  auto rows = query.Open();
  REQUIRE(rows.Step());
  CHECK_FALSE(rows.Text(0).has_value());
  CHECK_FALSE(rows.Blob(0).has_value());
  CHECK_FALSE(rows.Any(0).has_value());
}

TEST_CASE("a failing statement throws sqlite's error") {
  const auto [sql, message] =
      GENERATE(table<std::string_view, std::string_view>({
          {"SELEC 1", R"(near "SELEC": syntax error)"},
          {"SELECT 1 UNION ALL SELECT abs(-9223372036854775808)",
           "integer overflow"},
      }));
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  CHECK_THROWS_MATCHES(sqlite.Prepare(sql).Open().Exec(),
                       sqlextpp::exception::Sqlite,
                       Catch::Matchers::Message(std::string{message}));
}

TEST_CASE("assigning over a Cursor releases the query it held") {
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  auto first = sqlite.Prepare("SELECT 1");
  auto second = sqlite.Prepare("SELECT 2");
  auto rows = first.Open();

  rows = second.Open();

  CHECK_NOTHROW(first.Open());
  CHECK_THROWS_AS(second.Open(), sqlextpp::exception::CursorOpen);
  REQUIRE(rows.Step());
  CHECK(rows.Int(0) == 2);
}

TEST_CASE("moving a Cursor onto itself keeps it open") {
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT 1");
  auto rows = query.Open();
  auto& same = rows;

  rows = std::move(same);

  CHECK_THROWS_AS(query.Open(), sqlextpp::exception::CursorOpen);
  REQUIRE(rows.Step());
  CHECK(rows.Int(0) == 1);
}

TEST_CASE("Cursor::Iterator steps to the next row on a postfix increment") {
  const sqlextpp::testing::Db db;
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare("VALUES (1), (2)");
  auto rows = query.Open();
  auto row = rows.begin();
  row++;
  CHECK((*row).Int(0) == 2);
}
