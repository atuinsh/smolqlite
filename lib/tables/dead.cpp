#include "dead.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql =
    "CREATE TABLE main.{0}(grp, ord INTEGER NOT NULL)";

}  // namespace

Dead::Dead(sqlextpp::Sqlite3 db, std::int64_t configId)
    : db_(db), config_id_(configId) {}

auto Dead::Name() const -> std::string {
  return std::format("_smolqlite_{}_dead", config_id_);
}

auto Dead::Create(sqlextpp::Sqlite3 db, std::int64_t configId) -> Dead {
  const Dead table{db, configId};
  db.Exec(std::format(kCreateSql, table.Name()).c_str());
  return table;
}

}  // namespace smolqlite::tables
