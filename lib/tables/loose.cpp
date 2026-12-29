#include "loose.hpp"

#include <fmt/format.h>

#include <string>
#include <string_view>

#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql =
    "CREATE TABLE IF NOT EXISTS main.{0}("
    "grp PRIMARY KEY, next_ord INTEGER, counter) WITHOUT ROWID";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema WHERE type = 'table' AND name = ?1";

constexpr std::string_view kTracksSql = R"(
SELECT 1 FROM main.sqlite_schema
 WHERE type = 'trigger' AND name = '{0}_delete'
   AND tbl_name = ?1 COLLATE NOCASE)";

constexpr std::string_view kClearSql = "DELETE FROM main.{0}";

}  // namespace

Loose::Loose(sqlextpp::Sqlite3 db, ConfigId configId)
    : db_(db), config_id_(configId) {}

auto Loose::Name() const -> std::string {
  return fmt::format("_smolqlite_{}_loose", config_id_);
}

auto Loose::Tracks(const sqlextpp::Identifier& table) const -> bool {
  auto tracks = db_.Prepare(fmt::format(kTracksSql, Name()));
  return tracks.Open(table).Step();
}

void Loose::Create() const {
  sqlextpp::Sqlite3{db_}.Exec(fmt::format(kCreateSql, Name()).c_str());
}

void Loose::Clear() const {
  const auto name = Name();
  if (db_.Prepare(kExistsSql).Open(name).Step()) {
    sqlextpp::Sqlite3{db_}.Exec(fmt::format(kClearSql, name).c_str());
  }
}

}  // namespace smolqlite::tables
