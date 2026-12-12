#include <catch2/catch_amalgamated.hpp>

#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("Identifier::Quoted names the identifier in SQL") {
  const auto name = GENERATE(as<std::string>{}, "plain", "select", "with space",
                             R"(with"quote)", R"("")", "it's");
  const sqlextpp::testing::Db db;
  db.Exec(
      std::format("CREATE TABLE {} (x)", sqlextpp::Identifier{name}.Quoted())
          .c_str());
  auto query =
      sqlextpp::Sqlite3{db.Get()}.Prepare("SELECT name FROM sqlite_schema");
  auto rows = query.Open();
  REQUIRE(rows.Step());
  CHECK(rows.Text(0) == name);
}

TEST_CASE("Identifier rejects a NUL byte") {
  const std::string name{"a\0b", 3};
  CHECK_THROWS_AS(sqlextpp::Identifier{name},
                  sqlextpp::exception::InvalidIdentifier);
}
