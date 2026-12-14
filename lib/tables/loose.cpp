#include "loose.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql =
    "CREATE TABLE main.{0}(grp PRIMARY KEY, next_ord INTEGER, counter) "
    "WITHOUT ROWID";

}  // namespace

Loose::Loose(sqlextpp::Sqlite3 db, std::int64_t configId)
    : db_(db), config_id_(configId) {}

auto Loose::Name() const -> std::string {
  return std::format("_smolqlite_{}_loose", config_id_);
}

auto Loose::Exists() const -> bool {
  return db_.HasColumn(Name(), sqlextpp::Identifier{"grp"});
}

void Loose::Create() {
  db_.Exec(std::format(kCreateSql, Name()).c_str());
}

}  // namespace smolqlite::tables
