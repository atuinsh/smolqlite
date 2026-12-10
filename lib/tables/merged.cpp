#include "merged.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "../chunk.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kIdleGroupsSql = R"(
SELECT {2} FROM main.{1} INDEXED BY _smolqlite_{0}_inline
 WHERE {4} IS NOT NULL AND {4} IS NOT {5}
 GROUP BY {2} COLLATE BINARY
HAVING max({3} > ?1) = 0)";

constexpr std::string_view kInlineRowsSql = R"(
SELECT {3}, iif(octet_length({4}) <= {6}, {4}, NULL)
  FROM main.{1} INDEXED BY _smolqlite_{0}_inline
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY
   AND {4} IS NOT NULL AND {4} IS NOT {5}
 ORDER BY {3})";

constexpr std::string_view kMarkPackedSql = R"(
UPDATE main.{1} INDEXED BY _smolqlite_{0}_inline SET {4} = {5}
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {3} BETWEEN ?2 AND ?3
   AND {4} IS NOT NULL AND {4} IS NOT {5})";

}  // namespace

Merged::Merged(sqlextpp::Sqlite3 db, std::int64_t configId,
               const sqlextpp::Identifier& table, const Columns& columns)
    : db_(db),
      idle_groups_sql_(std::format(
          kIdleGroupsSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Counter.Quoted(), columns.Inline.Quoted(), kPackedMarker)),
      inline_rows_sql_(std::format(
          kInlineRowsSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(), kPackedMarker,
          Chunk::kMaxDecodedBytes)),
      mark_packed_sql_(std::format(
          kMarkPackedSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(), kPackedMarker)) {}

auto Merged::InlineColumn(std::string_view column) -> sqlextpp::Identifier {
  return sqlextpp::Identifier{std::format("{}_inline", column)};
}

auto Merged::IdleGroups(const sqlextpp::AnyValue& counter) const
    -> sqlextpp::Select<sqlextpp::OwnedValue> {
  return {
      db_,
      idle_groups_sql_,
      [](const sqlextpp::Query& row) -> sqlextpp::OwnedValue {
        return sqlextpp::OwnedValue{row.Any(0).value()};
      },
      counter,
  };
}

auto Merged::InlineRows(const sqlextpp::AnyValue& group) const
    -> sqlextpp::Select<InlineRow> {
  return {
      db_,
      inline_rows_sql_,
      [](const sqlextpp::Query& row) -> InlineRow {
        return {.Order = row.Int(0), .Value = row.Any(1)};
      },
      group,
  };
}

void Merged::MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders) {
  auto mark = db_.Prepare(mark_packed_sql_);
  static_cast<void>(mark.Bind(group, orders.First, orders.Last).Step());
}

}  // namespace smolqlite::tables
