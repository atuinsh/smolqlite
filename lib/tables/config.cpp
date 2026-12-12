#include "config.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql = R"(
CREATE TABLE IF NOT EXISTS {0}._smolqlite_config(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  tbl TEXT NOT NULL COLLATE NOCASE,
  col TEXT NOT NULL COLLATE NOCASE,
  options TEXT NOT NULL,
  format INTEGER NOT NULL,
  uid INTEGER,
  UNIQUE (tbl, col)))";

constexpr std::string_view kAddUidSql =
    "ALTER TABLE {0}._smolqlite_config ADD COLUMN uid INTEGER";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM {0}.sqlite_schema "
    "WHERE type = 'table' AND name = '_smolqlite_config'";

constexpr std::string_view kHasUidsSql =
    "SELECT 1 FROM pragma_table_info('_smolqlite_config', ?1) "
    "WHERE name = 'uid'";

constexpr std::string_view kFindSql =
    "SELECT id FROM {0}._smolqlite_config WHERE tbl = ?1 AND col = ?2";

constexpr std::string_view kOptionsSql =
    "SELECT options FROM {0}._smolqlite_config WHERE id = ?1";

constexpr std::string_view kUidSql =
    "SELECT uid FROM {0}._smolqlite_config WHERE id = ?1 AND uid IS NOT NULL";

constexpr std::string_view kInsertSql = R"(
INSERT INTO {0}._smolqlite_config(tbl, col, options, format, uid)
VALUES (?1, ?2, ?3, 1, random())
RETURNING id, uid)";

constexpr std::string_view kAllSql =
    "SELECT id, tbl, col, options FROM {0}._smolqlite_config";

constexpr std::string_view kUidsSql =
    "SELECT id, uid FROM {0}._smolqlite_config WHERE uid IS NOT NULL";

}  // namespace

Config::Config(sqlextpp::Sqlite3 db)
    : Config(db, sqlextpp::Identifier{"main"}) {}

Config::Config(sqlextpp::Sqlite3 db, sqlextpp::Identifier schema)
    : db_(db), schema_(std::move(schema)) {}

auto Config::Create(sqlextpp::Sqlite3 db) -> Config {
  Config config{db};
  db.Exec(std::format(kCreateSql, config.schema_.Quoted()).c_str());
  if (!config.HasUids()) {
    db.Exec(std::format(kAddUidSql, config.schema_.Quoted()).c_str());
  }

  return config;
}

auto Config::Exists() const -> bool {
  auto exists = db_.Prepare(std::format(kExistsSql, schema_.Quoted()));
  return exists.Open().Step();
}

auto Config::Find(std::string_view table, std::string_view column) const
    -> std::optional<std::int64_t> {
  auto find = db_.Prepare(std::format(kFindSql, schema_.Quoted()));
  auto found = find.Open(table, column);
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Int(0);
}

auto Config::Options(std::int64_t configId) const
    -> std::optional<std::string> {
  auto options = db_.Prepare(std::format(kOptionsSql, schema_.Quoted()));
  auto found = options.Open(configId);
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Text(0).transform(
      [](std::string_view text) -> std::string { return std::string{text}; });
}

auto Config::Uid(std::int64_t configId) const -> std::optional<std::int64_t> {
  if (!HasUids()) {
    return std::nullopt;
  }

  auto uid = db_.Prepare(std::format(kUidSql, schema_.Quoted()));
  auto found = uid.Open(configId);
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Int(0);
}

auto Config::Insert(std::string_view table, std::string_view column,
                    std::string_view options) -> std::optional<Ids> {
  auto insert = db_.Prepare(std::format(kInsertSql, schema_.Quoted()));
  auto inserted = insert.Open(table, column, options);
  if (!inserted.Step()) {
    return std::nullopt;
  }

  return Ids{.Id = inserted.Int(0), .Uid = inserted.Int(1)};
}

auto Config::All() const -> std::vector<Entry> {
  auto all = db_.Prepare(std::format(kAllSql, schema_.Quoted()));
  return all.Open() |
         std::views::transform([](const sqlextpp::Cursor& row) -> Entry {
           return {
               .Id = row.Int(0),
               .Table =
                   sqlextpp::Identifier{std::string{row.Text(1).value_or("")}},
               .Column =
                   sqlextpp::Identifier{std::string{row.Text(2).value_or("")}},
               .Options = std::string{row.Text(3).value_or("")},
           };
         }) |
         std::ranges::to<std::vector>();
}

auto Config::Uids() const -> std::vector<Ids> {
  if (!HasUids()) {
    return {};
  }

  auto uids = db_.Prepare(std::format(kUidsSql, schema_.Quoted()));
  return uids.Open() |
         std::views::transform([](const sqlextpp::Cursor& row) -> Ids {
           return {.Id = row.Int(0), .Uid = row.Int(1)};
         }) |
         std::ranges::to<std::vector>();
}

auto Config::HasUids() const -> bool {
  auto has_uids = db_.Prepare(kHasUidsSql);
  return has_uids.Open(std::string_view{schema_}).Step();
}

}  // namespace smolqlite::tables
