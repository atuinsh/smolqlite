#include "merged.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "smolqlite/chunk.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/utils.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kPackablePredicate =
    "{0} COLLATE BINARY >= '' AND {0} IS NOT {1}";

constexpr std::string_view kIdleGroupsSql = R"(
SELECT {2} FROM main.{1} AS packable INDEXED BY _smolqlite_{0}_inline
 WHERE {6}
 GROUP BY {2} COLLATE BINARY
HAVING max({4} > ?1) = 0
   AND EXISTS (
         SELECT 1 FROM main.{1} AS loose INDEXED BY _smolqlite_{0}_inline
          WHERE loose.{2} = packable.{2}
            AND loose.{2} = packable.{2} COLLATE BINARY
            AND {6}
            AND octet_length(loose.{5}) <= {8}
            AND (SELECT chunk.last_ord >= loose.{3} FROM main.{7} AS chunk
                  WHERE chunk.grp = +loose.{2} AND chunk.first_ord <= loose.{3}
                  ORDER BY chunk.first_ord DESC LIMIT 1) IS NOT TRUE)
   AND NOT EXISTS (
         SELECT 1 FROM main.{1} AS newer
          WHERE newer.{2} = packable.{2}
            AND newer.{2} = packable.{2} COLLATE BINARY
            AND newer.{4} > ?1))";

constexpr std::string_view kInlineRowsSql = R"(
SELECT {3}, iif(octet_length({4}) <= {6}, CAST({4} AS BLOB), NULL),
       typeof({4}) = 'text'
  FROM main.{1} INDEXED BY _smolqlite_{0}_inline
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {5}
 ORDER BY {3})";

constexpr std::string_view kMarkPackedSql = R"(
UPDATE main.{1} INDEXED BY _smolqlite_{0}_inline SET {4} = {6}
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {3} BETWEEN ?2 AND ?3
   AND {5})";

constexpr std::string_view kCurrentNamesSql = R"(
SELECT merged.name, merged.sql,
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 0),
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 1)
  FROM main.sqlite_schema AS inline_index
  JOIN main.sqlite_schema AS merged
    ON merged.type = 'table' AND merged.name = inline_index.tbl_name
 WHERE inline_index.type = 'index' AND inline_index.name = ?1)";

constexpr std::string_view kReadFunction = "_smolqlite_read";

constexpr std::string_view kBlanks = " \t\n\f\r";

constexpr unsigned char kFirstNonAsciiByte = 0x80;

enum class TokenKind : std::uint8_t { kWord, kQuoted, kString, kSymbol };

struct Token {
  TokenKind Kind;
  std::string Text;

  [[nodiscard]] auto IsName() const -> bool {
    return Kind == TokenKind::kWord || Kind == TokenKind::kQuoted;
  }

  [[nodiscard]] auto IsSymbol(char symbol) const -> bool {
    return Kind == TokenKind::kSymbol && Text == std::string_view{&symbol, 1};
  }
};

[[nodiscard]] auto IsWordChar(char character) -> bool {
  const auto byte = static_cast<unsigned char>(character);
  return std::isalnum(byte) != 0 || character == '_' || character == '$' ||
         byte >= kFirstNonAsciiByte;
}

[[nodiscard]] auto SkipBlanks(std::string_view sql) -> std::string_view {
  while (true) {
    sql.remove_prefix(std::min(sql.find_first_not_of(kBlanks), sql.size()));
    if (sql.starts_with("--")) {
      sql.remove_prefix(std::min(sql.find('\n'), sql.size()));
    } else if (sql.starts_with("/*")) {
      sql.remove_prefix(std::min(sql.find("*/", 2), sql.size() - 2) + 2);
    } else {
      return sql;
    }
  }
}

[[nodiscard]] auto TakeQuoted(std::string_view& sql) -> std::string {
  const char close = sql.front() == '[' ? ']' : sql.front();
  std::string text;
  sql.remove_prefix(1);
  while (true) {
    const auto end = std::min(sql.find(close), sql.size());
    text.append(sql.substr(0, end));
    sql.remove_prefix(std::min(end + 1, sql.size()));
    if (close == ']' || !sql.starts_with(close)) {
      return text;
    }

    text.push_back(close);
    sql.remove_prefix(1);
  }
}

[[nodiscard]] auto Tokenize(std::string_view sql) -> std::vector<Token> {
  std::vector<Token> tokens;
  for (sql = SkipBlanks(sql); !sql.empty(); sql = SkipBlanks(sql)) {
    const char first = sql.front();
    if (first == '\'') {
      tokens.push_back({.Kind = TokenKind::kString, .Text = TakeQuoted(sql)});
    } else if (first == '"' || first == '`' || first == '[') {
      tokens.push_back({.Kind = TokenKind::kQuoted, .Text = TakeQuoted(sql)});
    } else if (IsWordChar(first)) {
      const auto word = sql.substr(
          0, std::ranges::find_if_not(sql, IsWordChar) - sql.begin());
      tokens.push_back({.Kind = TokenKind::kWord, .Text = std::string{word}});
      sql.remove_prefix(word.size());
    } else {
      tokens.push_back(
          {.Kind = TokenKind::kSymbol, .Text = std::string{first}});
      sql.remove_prefix(1);
    }
  }

  return tokens;
}

[[nodiscard]] auto ReadInlineArgument(std::string_view tableSql,
                                      std::int64_t configId)
    -> std::optional<sqlextpp::Identifier> {
  const auto config_id = std::to_string(configId);
  const auto is_call = [&config_id](const auto& call) -> bool {
    const auto& [function, open, number, comma, inline_column, next] = call;
    return function.IsName() &&
           sqlextpp::EqualsNoCase(function.Text, kReadFunction) &&
           open.IsSymbol('(') && number.Kind == TokenKind::kWord &&
           number.Text == config_id && comma.IsSymbol(',') &&
           inline_column.IsName() && next.IsSymbol(',');
  };

  const auto tokens = Tokenize(tableSql);
  const auto calls = tokens | std::views::adjacent<6>;
  const auto call = std::ranges::find_if(calls, is_call);
  if (call == calls.end()) {
    return std::nullopt;
  }

  return sqlextpp::Identifier{std::get<4>(*call).Text};
}

}  // namespace

Merged::Merged(sqlextpp::Sqlite3 db, std::int64_t configId,
               const sqlextpp::Identifier& table, const Columns& columns)
    : db_(db),
      idle_groups_sql_(std::format(
          kIdleGroupsSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Counter.Quoted(),
          columns.Inline.Quoted(), PackablePredicate(columns.Inline),
          Chunks{db, configId}.Name(), Chunk::kMaxDecodedBytes)),
      inline_rows_sql_(std::format(
          kInlineRowsSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(),
          PackablePredicate(columns.Inline), Chunk::kMaxDecodedBytes)),
      mark_packed_sql_(std::format(
          kMarkPackedSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(),
          PackablePredicate(columns.Inline), kPackedMarker)) {}

auto Merged::InlineColumn(std::string_view column) -> sqlextpp::Identifier {
  return sqlextpp::Identifier{std::format("{}_inline", column)};
}

auto Merged::PackablePredicate(const sqlextpp::Identifier& inlineColumn)
    -> std::string {
  return std::format(kPackablePredicate, inlineColumn.Quoted(), kPackedMarker);
}

auto Merged::CurrentNames(sqlextpp::Sqlite3 db, std::int64_t configId,
                          Names stored) -> Names {
  const auto index = std::format("_smolqlite_{}_inline", configId);
  auto current = db.Prepare(kCurrentNamesSql);
  auto found = current.Open(index);
  if (!found.Step()) {
    return stored;
  }

  const auto name =
      [&found](int column,
               sqlextpp::Identifier& fallback) -> sqlextpp::Identifier {
    return found.Text(column)
        .transform([](std::string_view text) -> sqlextpp::Identifier {
          return sqlextpp::Identifier{std::string{text}};
        })
        .value_or(std::move(fallback));
  };

  return {
      .Table = name(0, stored.Table),
      .Inline = ReadInlineArgument(found.Text(1).value_or(""), configId)
                    .value_or(std::move(stored.Inline)),
      .Group = name(2, stored.Group),
      .Order = name(3, stored.Order),
  };
}

auto Merged::IdleGroups(const sqlextpp::AnyValue& counter) const
    -> sqlextpp::Select<sqlextpp::AnyValue> {
  return {
      db_,
      idle_groups_sql_,
      [](const sqlextpp::Cursor& row) -> sqlextpp::AnyValue {
        return row.Any(0).value();
      },
      counter,
  };
}

auto Merged::InlineRows(const sqlextpp::AnyValue& group) const
    -> sqlextpp::Select<InlineRow> {
  return {
      db_,
      inline_rows_sql_,
      [](const sqlextpp::Cursor& row) -> InlineRow {
        return {
            .Order = row.Int(0),
            .Type = row.Int(2) != 0 ? sqlextpp::StorageClass::kText
                                    : sqlextpp::StorageClass::kBlob,
            .Bytes = row.Blob(1),
        };
      },
      group,
  };
}

void Merged::MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders) {
  auto mark = db_.Prepare(mark_packed_sql_);
  mark.Open(group, orders.First, orders.Last).Exec();
}

}  // namespace smolqlite::tables
