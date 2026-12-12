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

constexpr const char* kCreateSql = R"(
CREATE TABLE IF NOT EXISTS main._smolqlite_config(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  tbl TEXT NOT NULL COLLATE NOCASE,
  col TEXT NOT NULL COLLATE NOCASE,
  options TEXT NOT NULL,
  format INTEGER NOT NULL,
  UNIQUE (tbl, col)))";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema "
    "WHERE type = 'table' AND name = '_smolqlite_config'";

constexpr std::string_view kFindSql =
    "SELECT id FROM main._smolqlite_config WHERE tbl = ?1 AND col = ?2";

constexpr std::string_view kOptionsSql =
    "SELECT options FROM main._smolqlite_config WHERE id = ?1";

constexpr std::string_view kInsertSql = R"(
INSERT INTO main._smolqlite_config(tbl, col, options, format)
VALUES (?1, ?2, ?3, 1)
RETURNING id)";

constexpr std::string_view kLiveSql = R"(
SELECT config.id, merged.name, merged.sql, config.options
  FROM main._smolqlite_config AS config
  JOIN main.sqlite_schema AS inline_index
    ON inline_index.type = 'index'
   AND inline_index.name = format('_smolqlite_%d_inline', config.id)
  JOIN main.sqlite_schema AS merged
    ON merged.type = 'table' AND merged.name = inline_index.tbl_name)";

constexpr std::string_view kEscapedQuote = R"("")";

class ReadArguments {
 public:
  ReadArguments(std::string_view sql, std::int64_t configId) {
    const auto call = std::format("_smolqlite_read({}, ", configId);
    if (const auto found = sql.find(call); found != std::string_view::npos) {
      rest_ = sql.substr(found + call.size());
    }
  }

  [[nodiscard]] auto Next(std::string_view delimiter)
      -> std::optional<sqlextpp::Identifier> {
    const auto sql = std::exchange(rest_, std::string_view{});
    if (!sql.starts_with('"')) {
      return std::nullopt;
    }

    auto close = sql.find('"', 1);
    while (close != std::string_view::npos &&
           sql.substr(close + 1).starts_with('"')) {
      close = sql.find('"', close + 2);
    }

    if (close == std::string_view::npos ||
        !sql.substr(close + 1).starts_with(delimiter)) {
      return std::nullopt;
    }

    rest_ = sql.substr(close + 1 + delimiter.size());
    return sqlextpp::Identifier{
        sql.substr(1, close - 1) | std::views::split(kEscapedQuote) |
        std::views::join_with('"') | std::ranges::to<std::string>()};
  }

 private:
  std::string_view rest_;
};

}  // namespace

Config::Config(sqlextpp::Sqlite3 db) : db_(db) {}

auto Config::Create(sqlextpp::Sqlite3 db) -> Config {
  db.Exec(kCreateSql);
  return Config{db};
}

auto Config::Exists() const -> bool {
  auto exists = db_.Prepare(kExistsSql);
  return exists.Open().Step();
}

auto Config::Find(std::string_view table, std::string_view column) const
    -> std::optional<std::int64_t> {
  auto find = db_.Prepare(kFindSql);
  auto found = find.Open(table, column);
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Int(0);
}

auto Config::Options(std::int64_t configId) const
    -> std::optional<std::string> {
  auto options = db_.Prepare(kOptionsSql);
  auto found = options.Open(configId);
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Text(0).transform(
      [](std::string_view text) -> std::string { return std::string{text}; });
}

auto Config::Insert(std::string_view table, std::string_view column,
                    std::string_view options) -> std::optional<std::int64_t> {
  auto insert = db_.Prepare(kInsertSql);
  auto inserted = insert.Open(table, column, options);
  if (!inserted.Step()) {
    return std::nullopt;
  }

  return inserted.Int(0);
}

auto Config::Live() const -> std::vector<Entry> {
  auto live = db_.Prepare(kLiveSql);
  std::vector<Entry> entries;
  for (const sqlextpp::Cursor& row : live.Open()) {
    ReadArguments arguments{row.Text(2).value_or(""), row.Int(0)};
    auto inline_column = arguments.Next(", ");
    auto group = arguments.Next(", ");
    auto order = arguments.Next(")");
    if (!inline_column || !group || !order) {
      continue;
    }

    entries.push_back({
        .Id = row.Int(0),
        .Table = sqlextpp::Identifier{std::string{row.Text(1).value_or("")}},
        .Inline = *std::move(inline_column),
        .Group = *std::move(group),
        .Order = *std::move(order),
        .Options = std::string{row.Text(3).value_or("")},
    });
  }

  return entries;
}

}  // namespace smolqlite::tables
