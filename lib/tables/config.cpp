#include "config.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr const char* kCreateSql = R"(
CREATE TABLE IF NOT EXISTS main._smolqlite_config(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  tbl TEXT NOT NULL COLLATE NOCASE,
  col TEXT NOT NULL COLLATE NOCASE,
  options TEXT NOT NULL,
  format INTEGER NOT NULL,
  UNIQUE (tbl, col)))";

constexpr std::string_view kFindSql =
    "SELECT id FROM main._smolqlite_config WHERE tbl = ?1 AND col = ?2";

constexpr std::string_view kInsertSql = R"(
INSERT INTO main._smolqlite_config(tbl, col, options, format)
VALUES (?1, ?2, ?3, 1)
RETURNING id)";

}  // namespace

Config::Config(sqlextpp::Sqlite3 db) : db_(db) {}

auto Config::Create(sqlextpp::Sqlite3 db) -> Config {
  db.Exec(kCreateSql);
  return Config{db};
}

auto Config::Find(std::string_view table, std::string_view column) const
    -> std::optional<std::int64_t> {
  auto find = db_.Prepare(kFindSql);
  if (!find.Bind(table, column).Step()) {
    return std::nullopt;
  }

  return find.Int(0);
}

auto Config::Insert(std::string_view table, std::string_view column,
                    std::string_view options) -> std::optional<std::int64_t> {
  auto insert = db_.Prepare(kInsertSql);
  if (!insert.Bind(table, column, options).Step()) {
    return std::nullopt;
  }

  return insert.Int(0);
}

}  // namespace smolqlite::tables
