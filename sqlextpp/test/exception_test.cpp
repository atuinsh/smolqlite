#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <expected>
#include <functional>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/memory.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("TryExcept maps each exception to an sqlite code and message") {
  const auto [raise, code, message] = GENERATE(table<std::function<void()>, int,
                                                     std::string_view>({
      {[] -> void { throw sqlextpp::exception::Internal{}; }, SQLITE_INTERNAL,
       "sqlextpp had an internal error: unexpected sqlextpp bug"},
      {[] -> void { throw sqlextpp::exception::Base{"boom"}; }, SQLITE_ERROR,
       "sqlextpp error: boom"},
      {[] -> void { throw std::bad_alloc{}; }, SQLITE_NOMEM, "out of memory"},
      {[] -> void { throw std::runtime_error{"boom"}; }, SQLITE_ERROR, "boom"},
      // NOLINTNEXTLINE(bugprone-std-exception-baseclass)
      {[] -> void { throw 1; }, SQLITE_ERROR,
       "unhandled exception. why are you throwing non-exceptions? evil."},
  }));
  char* raw = nullptr;
  const auto result = sqlextpp::TryExcept(raise, &raw);
  const sqlextpp::sql3::UniquePtr<char> error{raw};
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error() == code);
  REQUIRE(error != nullptr);
  CHECK(std::string_view{error.get()} == message);
}

TEST_CASE(
    "an SQLITE_NOMEM from sqlite returns from TryExcept as SQLITE_NOMEM") {
  const sqlextpp::testing::Db db;
  const auto result = sqlextpp::TryExcept(
      [&db] -> void { sqlextpp::ConsumeSqliteError(db.Get(), SQLITE_NOMEM); });
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error() == SQLITE_NOMEM);
}
