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
  inl TEXT NOT NULL,
  options TEXT NOT NULL,
  format INTEGER NOT NULL,
  uid INTEGER NOT NULL))";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM {0}.sqlite_schema "
    "WHERE type = 'table' AND name = '_smolqlite_config'";

constexpr std::string_view kFindSql =
    "SELECT id FROM {0}._smolqlite_config WHERE tbl = ?1 AND col = ?2";

constexpr std::string_view kOptionsSql =
    "SELECT options FROM {0}._smolqlite_config WHERE id = ?1";

constexpr std::string_view kUidSql =
    "SELECT uid FROM {0}._smolqlite_config WHERE id = ?1";

constexpr std::string_view kInsertSql = R"(
INSERT INTO {0}._smolqlite_config(tbl, col, inl, options, format, uid)
VALUES (?1, ?2, ?3, ?4, 1, random())
RETURNING id, uid)";

constexpr std::string_view kUpdateSql = R"(
UPDATE {0}._smolqlite_config SET tbl = ?2, col = ?3, inl = ?4, options = ?5
 WHERE id = ?1)";

constexpr std::string_view kAllSql =
    "SELECT id, tbl, col, inl, options FROM {0}._smolqlite_config";

constexpr std::string_view kKeysSql =
    "SELECT id, uid FROM {0}._smolqlite_config";

}  // namespace

Config::Config(sqlextpp::Sqlite3 db)
    : Config(db, sqlextpp::Identifier{"main"}) {}

Config::Config(sqlextpp::Sqlite3 db, sqlextpp::Identifier schema)
    : db_(db), schema_(std::move(schema)) {}

auto Config::Create(sqlextpp::Sqlite3 db) -> Config {
  Config config{db};
  db.Exec(std::format(kCreateSql, config.schema_.Quoted()).c_str());
  return config;
}

auto Config::Exists() const -> bool {
  auto exists = db_.Prepare(std::format(kExistsSql, schema_.Quoted()));
  return exists.Open().Step();
}

auto Config::Find(std::string_view table, std::string_view column) const
    -> std::optional<ConfigId> {
  auto find = db_.Prepare(std::format(kFindSql, schema_.Quoted()));
  auto found = find.Open(table, column);
  if (!found.Step()) {
    return std::nullopt;
  }

  return ConfigId{found.Int(0)};
}

auto Config::Options(ConfigId configId) const -> std::optional<std::string> {
  auto options = db_.Prepare(std::format(kOptionsSql, schema_.Quoted()));
  auto found = options.Open(configId.Value());
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Text(0).transform(
      [](std::string_view text) -> std::string { return std::string{text}; });
}

auto Config::Uid(ConfigId configId) const -> std::optional<std::int64_t> {
  auto uid = db_.Prepare(std::format(kUidSql, schema_.Quoted()));
  auto found = uid.Open(configId.Value());
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Int(0);
}

auto Config::Insert(std::string_view table, std::string_view column,
                    std::string_view inlineColumn, std::string_view options)
    -> std::optional<Ids> {
  auto insert = db_.Prepare(std::format(kInsertSql, schema_.Quoted()));
  auto inserted = insert.Open(table, column, inlineColumn, options);
  if (!inserted.Step()) {
    return std::nullopt;
  }

  return Ids{.Id = ConfigId{inserted.Int(0)}, .Uid = inserted.Int(1)};
}

void Config::Update(const Entry& entry) {
  auto update = db_.Prepare(std::format(kUpdateSql, schema_.Quoted()));
  update
      .Open(entry.Id.Value(), entry.Table, entry.Column, entry.Inline,
            entry.Options)
      .Exec();
}

auto Config::All() const -> std::vector<Entry> {
  auto all = db_.Prepare(std::format(kAllSql, schema_.Quoted()));
  return all.Open() |
         std::views::transform([](const sqlextpp::Cursor& row) -> Entry {
           return {
               .Id = ConfigId{row.Int(0)},
               .Table =
                   sqlextpp::Identifier{std::string{row.Text(1).value_or("")}},
               .Column =
                   sqlextpp::Identifier{std::string{row.Text(2).value_or("")}},
               .Inline =
                   sqlextpp::Identifier{std::string{row.Text(3).value_or("")}},
               .Options = std::string{row.Text(4).value_or("")},
           };
         }) |
         std::ranges::to<std::vector>();
}

auto Config::Keys() const -> std::vector<Ids> {
  if (!Exists()) {
    return {};
  }

  auto keys = db_.Prepare(std::format(kKeysSql, schema_.Quoted()));
  return keys.Open() |
         std::views::transform([](const sqlextpp::Cursor& row) -> Ids {
           return {.Id = ConfigId{row.Int(0)}, .Uid = row.Int(1)};
         }) |
         std::ranges::to<std::vector>();
}

}  // namespace smolqlite::tables
