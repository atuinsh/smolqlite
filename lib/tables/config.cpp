#include "config.hpp"

#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/ranges.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr const char* kCreateSql = R"(
CREATE TABLE IF NOT EXISTS main._smolqlite_config(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  tbl TEXT NOT NULL COLLATE NOCASE,
  col TEXT NOT NULL COLLATE NOCASE,
  inl TEXT NOT NULL,
  options TEXT NOT NULL,
  format INTEGER NOT NULL))";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema "
    "WHERE type = 'table' AND name = '_smolqlite_config'";

constexpr std::string_view kNewerFormatSql =
    "SELECT format FROM main._smolqlite_config WHERE id = ?1 AND format > ?2";

constexpr std::string_view kNewerFormatsSql =
    "SELECT id, format FROM main._smolqlite_config WHERE format > ?1";

constexpr std::string_view kFindSql =
    "SELECT id FROM main._smolqlite_config WHERE tbl = ?1 AND col = ?2";

constexpr std::string_view kOptionsSql =
    "SELECT options FROM main._smolqlite_config WHERE id = ?1";

constexpr std::string_view kInsertSql = R"(
INSERT INTO main._smolqlite_config(tbl, col, inl, options, format)
VALUES (?1, ?2, ?3, ?4, ?5)
RETURNING id)";

constexpr std::string_view kUpdateSql = R"(
UPDATE main._smolqlite_config SET tbl = ?2, col = ?3, inl = ?4, options = ?5
 WHERE id = ?1)";

constexpr std::string_view kAllSql =
    "SELECT id, tbl, col, inl, options FROM main._smolqlite_config";

}  // namespace

NewerFormat::NewerFormat(ConfigId config, std::int64_t format)
    : sqlextpp::exception::Base(std::format(
          "_smolqlite_config id {} has format {}, but this version of "
          "smolqlite only supports formats up to {}; upgrade smolqlite",
          config, format, Config::kFormat)) {}

Config::Config(sqlextpp::Sqlite3 db) : db_(db) {}

auto Config::Create(sqlextpp::Sqlite3 db) -> Config {
  db.Exec(kCreateSql);
  return Config{db};
}

auto Config::Exists() const -> bool {
  auto exists = db_.Prepare(kExistsSql);
  return exists.Open().Step();
}

void Config::RequireKnownFormat(ConfigId configId) const {
  auto newer = db_.Prepare(kNewerFormatSql);
  if (auto found = newer.Open(configId.Value(), kFormat); found.Step()) {
    throw NewerFormat{configId, found.Int(0)};
  }
}

void Config::RequireKnownFormats() const {
  auto newer = db_.Prepare(kNewerFormatsSql);
  if (auto found = newer.Open(kFormat); found.Step()) {
    throw NewerFormat{ConfigId{found.Int(0)}, found.Int(1)};
  }
}

auto Config::Find(std::string_view table, std::string_view column) const
    -> std::optional<ConfigId> {
  auto find = db_.Prepare(kFindSql);
  auto found = find.Open(table, column);
  if (!found.Step()) {
    return std::nullopt;
  }

  return ConfigId{found.Int(0)};
}

auto Config::Options(ConfigId configId) const -> std::optional<std::string> {
  auto options = db_.Prepare(kOptionsSql);
  auto found = options.Open(configId.Value());
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Text(0).transform(
      [](std::string_view text) -> std::string { return std::string{text}; });
}

auto Config::Insert(std::string_view table, std::string_view column,
                    std::string_view inlineColumn, std::string_view options)
    -> std::optional<ConfigId> {
  auto insert = db_.Prepare(kInsertSql);
  auto inserted = insert.Open(table, column, inlineColumn, options, kFormat);
  if (!inserted.Step()) {
    return std::nullopt;
  }

  return ConfigId{inserted.Int(0)};
}

void Config::Update(const Entry& entry) {
  auto update = db_.Prepare(kUpdateSql);
  update
      .Open(entry.Id.Value(), entry.Table, entry.Column, entry.Inline,
            entry.Options)
      .Exec();
}

auto Config::All() const -> std::vector<Entry> {
  auto all = db_.Prepare(kAllSql);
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
         sqlextpp::ToVector{};
}

}  // namespace smolqlite::tables
