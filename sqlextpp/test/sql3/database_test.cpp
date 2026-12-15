#include <catch2/catch_amalgamated.hpp>

#include <ranges>
#include <string>
#include <vector>

#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("Sqlite3::Databases lists each database's name in order") {
  const sqlextpp::testing::Db db;
  db.Exec(R"(
    ATTACH ':memory:' AS b;
    ATTACH ':memory:' AS "we""ird";
    DETACH b;
    ATTACH ':memory:' AS c;)");

  CHECK(std::ranges::to<std::vector<std::string>>(
            sqlextpp::Sqlite3{db.Get()}.Databases()) ==
        std::vector<std::string>{"main", "temp", "we\"ird", "c"});
}

TEST_CASE(
    "Databases::Iterator's postfix increment returns the database it left") {
  const sqlextpp::testing::Db db;
  auto database = sqlextpp::Sqlite3{db.Get()}.Databases().begin();

  const auto previous = database++;

  CHECK(*previous == "main");
  CHECK(*database == "temp");
}
