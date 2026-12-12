#include <catch2/catch_amalgamated.hpp>

#include <filesystem>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/sql3/database.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("Sqlite3::Databases lists each database's name and file in order") {
  const auto path =
      std::filesystem::temp_directory_path() / "sqlextpp_databases_test.db";
  std::filesystem::remove(path);
  {
    const sqlextpp::testing::Db db;
    db.Exec(std::format(R"(
      ATTACH ':memory:' AS b;
      ATTACH ':memory:' AS "we""ird";
      DETACH b;
      ATTACH '{}' AS c;)",
                        path.string())
                .c_str());

    const auto databases =
        sqlextpp::Sqlite3{db.Get()}.Databases() |
        std::views::transform(
            [](const sqlextpp::Database& database) -> std::string {
              return std::format(
                  "{}={}", database.Name,
                  std::filesystem::path{database.File}.filename().string());
            }) |
        std::ranges::to<std::vector>();

    CHECK(databases == std::vector<std::string>{
                           "main=",
                           "temp=",
                           "we\"ird=",
                           "c=sqlextpp_databases_test.db",
                       });
  }

  std::filesystem::remove(path);
}
