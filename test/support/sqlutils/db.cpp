#include "sqlutils/db.hpp"

#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "smolqlite/fxns/column.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"
#include "sqlutils/zstd.hpp"

namespace smolqlite::sqlutils {

namespace {

constexpr std::string_view kMismatchesSql = R"(
SELECT group_concat(key, ' ')
  FROM (SELECT coalesce(expected.grp, actual.grp) || '/' ||
               coalesce(expected.ord, actual.ord) AS key
          FROM {} AS expected
          FULL JOIN {} AS actual
            ON actual.grp = +expected.grp AND actual.ord = expected.ord
         WHERE expected.ord IS NULL OR actual.ord IS NULL OR ({}) IS NOT TRUE
         LIMIT 10))";

}  // namespace

Db::Db() : Db(":memory:") {}

Db::Db(const char* filename) : sqlextpp::testing::Db(filename) {
  LoadExtension();
  sqlextpp::Sqlite3 sqlite{Get()};
  sqlite.CreateFunction<Zstd>();
  sqlite.CreateFunction<Unzstd>();
}

void Db::LoadExtension() const {
  const char* const path = std::getenv("SMOLQLITE_EXTENSION");
  if (path == nullptr) {
    throw std::runtime_error{
        "SMOLQLITE_EXTENSION is not set; run the target through buck2"};
  }

  Load(path, "sqlite3_smolqlite_init");
}

void Db::CreateTable(std::string_view table) const {
  Exec(std::format("CREATE TABLE {} (grp NOT NULL, ord INTEGER NOT NULL, body, "
                   "UNIQUE (grp, ord))",
                   table)
           .c_str());
}

void Db::Merge(std::string_view table, std::vector<Tier> tiers) const {
  Merge(table, {
                   .Group = sqlextpp::Identifier{"grp"},
                   .Order = sqlextpp::Identifier{"ord"},
                   .Tiers = std::move(tiers),
               });
}

void Db::Merge(std::string_view table,
               const fxns::MergeColumn::Options& options) const {
  Exec(std::format("SELECT smolqlite_column('{}', 'body', '{}')", table,
                   options.ToJson())
           .c_str());
}

void Db::Service() const {
  Exec("SELECT smolqlite_service(60000)");
}

auto Db::Int(std::string_view sql) const -> std::int64_t {
  auto query = sqlextpp::Sqlite3{Get()}.Prepare(sql);
  auto rows = query.Open();
  static_cast<void>(rows.Step());
  return rows.Int(0);
}

auto Db::Mismatches(std::string_view expected, std::string_view actual,
                    std::string_view same) const -> std::optional<std::string> {
  auto query = sqlextpp::Sqlite3{Get()}.Prepare(
      std::format(kMismatchesSql, expected, actual, same));
  auto rows = query.Open();
  static_cast<void>(rows.Step());
  return rows.Text(0).transform(
      [](std::string_view keys) -> std::string { return std::string{keys}; });
}

}  // namespace smolqlite::sqlutils
