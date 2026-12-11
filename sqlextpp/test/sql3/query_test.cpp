#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

SQLITE_EXTENSION_INIT3

namespace {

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
