#include "merged.hpp"

#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "../chunk.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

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

constexpr std::string_view kIdleGroupsInTierSql = R"(
SELECT DISTINCT grp FROM main.{0} AS chunk
 WHERE tier = ?1 AND idle_since_ms <= ?2
   AND NOT EXISTS (
         SELECT 1 FROM main.{0} AS newer
          WHERE newer.grp = chunk.grp AND newer.idle_since_ms > ?2)
   AND NOT EXISTS (
         SELECT 1 FROM main.{1} AS newer
          WHERE newer.{2} = chunk.grp
            AND newer.{2} = chunk.grp COLLATE BINARY
            AND newer.{3} > ?3))";

constexpr std::string_view kPackedOrdersSql = R"(
SELECT {2} FROM main.{0}
 WHERE {1} = ?1 AND {1} = ?1 COLLATE BINARY AND {3} IS {4}
 ORDER BY {2})";

constexpr std::string_view kInlineRowsSql = R"(
SELECT {3}, iif(octet_length({4}) <= {6}, {4}, NULL)
  FROM main.{1} INDEXED BY _smolqlite_{0}_inline
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {5}
 ORDER BY {3})";

constexpr std::string_view kMarkPackedSql = R"(
UPDATE main.{1} INDEXED BY _smolqlite_{0}_inline SET {4} = {6}
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {3} BETWEEN ?2 AND ?3
   AND {5})";

}  // namespace

Merged::Merged(sqlextpp::Sqlite3 db, std::int64_t configId,
               const sqlextpp::Identifier& table, const Columns& columns)
    : db_(db),
      idle_groups_sql_(std::format(
          kIdleGroupsSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Counter.Quoted(),
          columns.Inline.Quoted(), PackablePredicate(columns.Inline),
          Chunks{db, configId}.Name(), Chunk::kMaxDecodedBytes)),
      idle_groups_in_tier_sql_(std::format(
          kIdleGroupsInTierSql, Chunks{db, configId}.Name(), table.Quoted(),
          columns.Group.Quoted(), columns.Counter.Quoted())),
      packed_orders_sql_(std::format(
          kPackedOrdersSql, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(), kPackedMarker)),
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

auto Merged::IdleGroupsInTier(std::int64_t tier, const Idle& idle) const
    -> std::vector<sqlextpp::OwnedValue> {
  auto groups = db_.Prepare(idle_groups_in_tier_sql_);
  return groups.Open(tier, idle.Since.time_since_epoch().count(),
                     idle.Counter) |
         std::views::transform(
             [](const sqlextpp::Cursor& row) -> sqlextpp::OwnedValue {
               return sqlextpp::OwnedValue{row.Any(0).value()};
             }) |
         std::ranges::to<std::vector>();
}

auto Merged::PackedOrders(const sqlextpp::AnyValue& group) const
    -> std::vector<std::int64_t> {
  auto packed = db_.Prepare(packed_orders_sql_);
  return packed.Open(group) |
         std::views::transform([](const sqlextpp::Cursor& row) -> std::int64_t {
           return row.Int(0);
         }) |
         std::ranges::to<std::vector>();
}

auto Merged::InlineRows(const sqlextpp::AnyValue& group) const
    -> sqlextpp::Select<InlineRow> {
  return {
      db_,
      inline_rows_sql_,
      [](const sqlextpp::Cursor& row) -> InlineRow {
        return {.Order = row.Int(0), .Value = row.Any(1)};
      },
      group,
  };
}

void Merged::MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders) {
  auto mark = db_.Prepare(mark_packed_sql_);
  mark.Open(group, orders.First, orders.Last).Exec();
}

}  // namespace smolqlite::tables
