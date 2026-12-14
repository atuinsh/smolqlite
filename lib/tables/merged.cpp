#include "merged.hpp"

#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>

#include "smolqlite/chunk.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/storage_class.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kPackablePredicate =
    "{0} COLLATE BINARY >= '' AND {0} IS NOT {1}";

constexpr std::string_view kIdleGroupsSql = R"(
SELECT {2}, {10} FROM main.{1} AS packable INDEXED BY _smolqlite_{0}_inline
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

constexpr std::string_view kTriedIdleGroupsSql = R"(
SELECT idle.grp, idle.from_ord FROM (
  SELECT packable.{2} AS grp,
         iif(max(packable.{4}) <= tried.counter, tried.next_ord, {10})
           AS from_ord
    FROM main.{1} AS packable INDEXED BY _smolqlite_{0}_inline
    LEFT JOIN main.{9} AS tried ON tried.grp = +packable.{2}
   WHERE {6}
   GROUP BY packable.{2} COLLATE BINARY
  HAVING max(packable.{4} > ?1) = 0) AS idle
 WHERE EXISTS (
         SELECT 1 FROM main.{1} AS loose INDEXED BY _smolqlite_{0}_inline
          WHERE loose.{2} = idle.grp
            AND loose.{2} = idle.grp COLLATE BINARY
            AND loose.{3} >= idle.from_ord
            AND {6}
            AND octet_length(loose.{5}) <= {8}
            AND (SELECT chunk.last_ord >= loose.{3} FROM main.{7} AS chunk
                  WHERE chunk.grp = +loose.{2} AND chunk.first_ord <= loose.{3}
                  ORDER BY chunk.first_ord DESC LIMIT 1) IS NOT TRUE)
   AND NOT EXISTS (
         SELECT 1 FROM main.{1} AS newer
          WHERE newer.{2} = idle.grp
            AND newer.{2} = idle.grp COLLATE BINARY
            AND newer.{4} > ?1))";

template <typename... Args>
[[nodiscard]] auto FormatIdleGroupsSql(bool tried, const Args&... args)
    -> std::string {
  return tried ? std::format(kTriedIdleGroupsSql, args...)
               : std::format(kIdleGroupsSql, args...);
}

constexpr std::string_view kInlineRowsSql = R"(
SELECT {3}, iif(octet_length({4}) <= {6}, CAST({4} AS BLOB), NULL),
       typeof({4}) = 'text'
  FROM main.{1} INDEXED BY _smolqlite_{0}_inline
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {3} >= ?2 AND {5}
 ORDER BY {3})";

constexpr std::string_view kMarkTriedSql = R"(
INSERT OR REPLACE INTO main.{6}(grp, next_ord, counter)
SELECT ?1, iif(?2 < {7}, ?2 + 1, NULL), max({4})
  FROM main.{1} INDEXED BY _smolqlite_{0}_inline
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {5}
HAVING count(*) > 0)";

constexpr std::string_view kForgetTriedSql = R"(
CREATE TRIGGER main.{0}_update AFTER UPDATE OF {2}, {3}, {4} ON {1}
BEGIN
  DELETE FROM {0} WHERE grp = OLD.{2};
  DELETE FROM {0} WHERE grp = NEW.{2};
END;
CREATE TRIGGER main.{0}_delete AFTER DELETE ON {1}
BEGIN
  DELETE FROM {0} WHERE grp = OLD.{2};
END)";

constexpr std::string_view kMarkPackedSql = R"(
UPDATE main.{1} INDEXED BY _smolqlite_{0}_inline SET {4} = {6}
 WHERE {2} = ?1 AND {2} = ?1 COLLATE BINARY AND {3} BETWEEN ?2 AND ?3
   AND {5})";

}  // namespace

Merged::Merged(sqlextpp::Sqlite3 db, std::int64_t configId,
               const sqlextpp::Identifier& table, const Columns& columns)
    : db_(db),
      loose_(db, configId),
      idle_groups_sql_(FormatIdleGroupsSql(
          loose_.Exists(), configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Counter.Quoted(),
          columns.Inline.Quoted(), PackablePredicate(columns.Inline),
          Chunks{db, configId}.Name(), Chunk::kMaxDecodedBytes, loose_.Name(),
          std::numeric_limits<std::int64_t>::min())),
      inline_rows_sql_(std::format(
          kInlineRowsSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(),
          PackablePredicate(columns.Inline), Chunk::kMaxDecodedBytes)),
      mark_packed_sql_(std::format(
          kMarkPackedSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Inline.Quoted(),
          PackablePredicate(columns.Inline), kPackedMarker)),
      mark_tried_sql_(std::format(
          kMarkTriedSql, configId, table.Quoted(), columns.Group.Quoted(),
          columns.Order.Quoted(), columns.Counter.Quoted(),
          PackablePredicate(columns.Inline), loose_.Name(),
          std::numeric_limits<std::int64_t>::max())),
      forget_tried_sql_(std::format(kForgetTriedSql, loose_.Name(),
                                    table.Quoted(), columns.Group.Quoted(),
                                    columns.Order.Quoted(),
                                    columns.Inline.Quoted())) {}

auto Merged::InlineColumn(std::string_view column) -> sqlextpp::Identifier {
  return sqlextpp::Identifier{std::format("{}_inline", column)};
}

auto Merged::PackablePredicate(const sqlextpp::Identifier& inlineColumn)
    -> std::string {
  return std::format(kPackablePredicate, inlineColumn.Quoted(), kPackedMarker);
}

auto Merged::IdleGroups(const sqlextpp::AnyValue& counter) const
    -> sqlextpp::Select<IdleGroup> {
  return {
      db_,
      idle_groups_sql_,
      [](const sqlextpp::Cursor& row) -> IdleGroup {
        return {.Group = row.Any(0).value(), .FromOrder = row.Int(1)};
      },
      counter,
  };
}

auto Merged::InlineRows(const IdleGroup& group) const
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
      group.Group,
      group.FromOrder,
  };
}

void Merged::MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders) {
  auto mark = db_.Prepare(mark_packed_sql_);
  mark.Open(group, orders.First, orders.Last).Exec();
}

void Merged::MarkTried(const sqlextpp::AnyValue& group,
                       std::int64_t throughOrder) {
  if (!loose_.Exists()) {
    loose_.Create();
    db_.Exec(forget_tried_sql_.c_str());
  }

  auto mark = db_.Prepare(mark_tried_sql_);
  mark.Open(group, throughOrder).Exec();
}

}  // namespace smolqlite::tables
