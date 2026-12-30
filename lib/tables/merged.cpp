#include "merged.hpp"

#include <fmt/format.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "checkpoints.hpp"
#include "chunks.hpp"
#include "config.hpp"
#include "dead.hpp"
#include "loose.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/schema.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sweep.hpp"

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
  return tried ? fmt::format(kTriedIdleGroupsSql, args...)
               : fmt::format(kIdleGroupsSql, args...);
}

constexpr std::string_view kIdleGroupsInTierSql = R"(
SELECT grp FROM main.{0} AS chunk
 WHERE tier = ?1 AND idle_since_ms <= ?2
 GROUP BY grp
HAVING NOT EXISTS (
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
   AND {2} BETWEEN ?2 AND ?3
 ORDER BY {2})";

constexpr std::string_view kAnySql = "SELECT 1 FROM main.{0} LIMIT 1";

constexpr std::string_view kCensusSql = R"(
SELECT id, grp, row_count,
       (SELECT count(*) FROM main.{1} AS packed
         WHERE packed.{2} = chunk.grp
           AND packed.{2} = chunk.grp COLLATE BINARY
           AND packed.{4} IS {5}
           AND packed.{3} BETWEEN chunk.first_ord AND chunk.last_ord)
  FROM main.{0} AS chunk
 WHERE id > ?1 AND id <= ?2
 ORDER BY id)";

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

// REPLACE fires neither the delete nor the update trigger, and the new row can
// keep the counter of the old one, so inserts forget the group too.
constexpr std::string_view kForgetTriedSql = R"(
CREATE TRIGGER main.{0}_update AFTER UPDATE OF {2}, {3}, {4} ON {1}
BEGIN
  DELETE FROM {0} WHERE grp = OLD.{2};
  DELETE FROM {0} WHERE grp = NEW.{2};
END;
CREATE TRIGGER main.{0}_insert AFTER INSERT ON {1}
BEGIN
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

constexpr std::string_view kMarkRowPackedSql = R"(
UPDATE main.{0} SET {3} = {5}
 WHERE {1} = ?1 AND {1} = ?1 COLLATE BINARY AND {2} = ?2 AND {4})";

// REPLACE doesn't fire the delete trigger for the row that it deletes, so a row
// written at a key that a chunk covers marks that key as dead too. The chunk may
// never have held the key, which the reclaimer finds out.
constexpr std::string_view kCreateObjectsSql = R"(
CREATE INDEX IF NOT EXISTS main._smolqlite_{0}_names ON {1}({9}, {4}, {2}, {3}{10})
WHERE 0;
CREATE INDEX IF NOT EXISTS main._smolqlite_{0}_inline ON {1}({2}, {3})
WHERE {8};
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_delete AFTER DELETE ON {1}
WHEN OLD.{4} IS {5}
 AND (SELECT last_ord >= OLD.{3} FROM {7}
       WHERE grp = OLD.{2} AND first_ord <= OLD.{3}
       ORDER BY first_ord DESC LIMIT 1) IS TRUE
BEGIN
  INSERT INTO {6}(grp, ord) VALUES (OLD.{2}, OLD.{3})
  ON CONFLICT DO NOTHING;
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_update AFTER UPDATE OF {4} ON {1}
WHEN OLD.{4} IS {5} AND NEW.{4} IS NOT {5}
 AND (SELECT last_ord >= OLD.{3} FROM {7}
       WHERE grp = OLD.{2} AND first_ord <= OLD.{3}
       ORDER BY first_ord DESC LIMIT 1) IS TRUE
BEGIN
  INSERT INTO {6}(grp, ord) VALUES (OLD.{2}, OLD.{3})
  ON CONFLICT DO NOTHING;
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_insert AFTER INSERT ON {1}
WHEN NEW.{4} IS NOT {5}
 AND (SELECT last_ord >= NEW.{3} FROM {7}
       WHERE grp = NEW.{2} AND first_ord <= NEW.{3}
       ORDER BY first_ord DESC LIMIT 1) IS TRUE
BEGIN
  INSERT INTO {6}(grp, ord) VALUES (NEW.{2}, NEW.{3})
  ON CONFLICT DO NOTHING;
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_move AFTER UPDATE OF {2}, {3} ON {1}
WHEN NEW.{4} IS NOT {5}
 AND (NEW.{2} IS NOT OLD.{2} COLLATE BINARY
      OR NEW.{3} IS NOT OLD.{3} COLLATE BINARY)
 AND (SELECT last_ord >= NEW.{3} FROM {7}
       WHERE grp = NEW.{2} AND first_ord <= NEW.{3}
       ORDER BY first_ord DESC LIMIT 1) IS TRUE
BEGIN
  INSERT INTO {6}(grp, ord) VALUES (NEW.{2}, NEW.{3})
  ON CONFLICT DO NOTHING;
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_rekey BEFORE UPDATE OF {2}, {3} ON {1}
WHEN OLD.{4} IS {5}
 AND (NEW.{2} IS NOT OLD.{2} COLLATE BINARY
      OR NEW.{3} IS NOT OLD.{3} COLLATE BINARY)
 AND EXISTS (SELECT 1 FROM {7}
             WHERE grp = OLD.{2} AND OLD.{3} BETWEEN first_ord AND last_ord)
BEGIN
  SELECT RAISE(ABORT, 'smolqlite: cannot change the group or order of a merged row');
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_order_insert BEFORE INSERT ON {1}
WHEN typeof(NEW.{3}) IS NOT 'integer'
BEGIN
  SELECT RAISE(ABORT, 'smolqlite: order values must be integers');
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_order_update BEFORE UPDATE OF {3} ON {1}
WHEN typeof(NEW.{3}) IS NOT 'integer'
BEGIN
  SELECT RAISE(ABORT, 'smolqlite: order values must be integers');
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_marker_insert AFTER INSERT ON {1}
WHEN NEW.{4} IS {5} AND NEW.{9} IS NOT {5}
BEGIN
  SELECT RAISE(ABORT, 'smolqlite: cannot write x'''' over a packed value');
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_marker_update AFTER UPDATE OF {4} ON {1}
WHEN NEW.{4} IS {5} AND NEW.{9} IS NOT {5}
BEGIN
  SELECT RAISE(ABORT, 'smolqlite: cannot write x'''' over a packed value');
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_marker_rekey AFTER UPDATE ON {1}
WHEN NEW.{4} IS {5} AND NEW.{9} IS NOT {5}
 AND (NEW.{2} IS NOT OLD.{2} COLLATE BINARY
      OR NEW.{3} IS NOT OLD.{3} COLLATE BINARY)
BEGIN
  SELECT RAISE(ABORT, 'smolqlite: cannot write x'''' over a packed value');
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_newest_delete AFTER DELETE ON {1}
WHEN {11} AND OLD.{12} < {14}
 AND (SELECT counter = OLD.{12}
          OR (typeof(counter) = 'integer' AND counter < OLD.{12}) FROM {13}
       ORDER BY time_ms DESC, rowid DESC LIMIT 1) IS TRUE
BEGIN
  UPDATE {13} SET counter = min(CAST(counter AS REAL), OLD.{12} - 0.5);
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_reuse_insert AFTER INSERT ON {1}
WHEN {11} AND NEW.{12} < {14}
 AND (SELECT counter = NEW.{12}
          OR (typeof(counter) = 'real' AND counter > NEW.{12}) FROM {13}
       ORDER BY time_ms DESC, rowid DESC LIMIT 1) IS TRUE
BEGIN
  UPDATE {13} SET counter = NEW.{12} - 0.5 WHERE counter >= NEW.{12};
END;)";

// SQLite hands out the rowids of the newest rows again once they are deleted.
// A new row can only take a rowid that a checkpoint covers after the row that
// the newest checkpoint points at is gone. That checkpoint then moves half a
// rowid down, which covers the same rows but leaves it a real number, and the
// next row to take a covered rowid lowers the checkpoints below itself.
//
// REPLACE doesn't fire the delete trigger, so a row inserted right where the
// newest checkpoint points lowers it too. REPLACE can also move that row to a
// new rowid above the checkpoint, so deleting any row above it turns it into a
// real number as well. That updates every checkpoint, because a subquery that
// finds the newest one makes SQLite build a temporary table. Replacing an older
// row counts as an update: lowering the checkpoints would make every row above
// it look new.
//
// The triggers must not name the merged table: a rename under
// `PRAGMA legacy_alter_table` leaves such a name behind, and every write fails.
//
// A double can only hold half a rowid below this.
constexpr std::int64_t kHalvesEnd = 4'503'599'627'370'496;  // 2^52

constexpr std::ptrdiff_t kObjects =
    std::ranges::distance(
        std::views::split(kCreateObjectsSql, std::string_view{"CREATE "})) -
    1;

constexpr std::string_view kObjectsSql = R"(
SELECT count(*) FROM main.sqlite_schema
 WHERE type IN ('index', 'trigger') AND tbl_name = ?1 COLLATE NOCASE
   AND name GLOB '_smolqlite_{0}_*' AND name NOT GLOB '_smolqlite_{0}_loose_*')";

// This is such a funny hack. The initial implementation of smolqlite had a bug
// wherein renaming a table would cause all the smolqlite ops to fail, as they
// relied on the table name.
//
// Unfortunately, sqlite doesn't give us a stable identifier for a table, but
// indices follow the table names---if you have an index on a table, and you
// rename the table, then the index will follow the rename.
//
// What this is doing is using the pragma_index_info pragma to pull out names
// from this index, which reacts to table renames.
constexpr std::string_view kCurrentNamesSql = R"(
SELECT tbl_name,
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 0),
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 1),
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 2),
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 3),
       (SELECT name FROM pragma_index_info(?1, 'main') WHERE seqno = 4)
  FROM main.sqlite_schema
 WHERE type = 'index' AND name = ?1)";

enum class NameColumn : std::uint8_t {
  kTable,
  kColumn,
  kInline,
  kGroup,
  kOrder,
  kCounter,
};

[[nodiscard]] auto IsColumn(sqlextpp::Sqlite3 db,
                            const sqlextpp::Identifier& table,
                            const sqlextpp::Identifier& column) -> bool {
  return sqlextpp::TableSchema::FromDb(db, "main", table)
      .transform([&column](const sqlextpp::TableSchema& schema) -> bool {
        return schema.Column(column).has_value();
      })
      .value_or(false);
}

[[nodiscard]] auto IsRowid(sqlextpp::Sqlite3 db,
                           const sqlextpp::Identifier& table,
                           const sqlextpp::Identifier& counter) -> bool {
  const auto index =
      [](const sqlextpp::ColumnSchema& column) -> sqlextpp::ColumnIdx {
    return column.Idx;
  };
  return sqlextpp::TableSchema::FromDb(db, "main", table)
      .transform([&](const sqlextpp::TableSchema& schema) -> bool {
        const auto column = schema.Column(counter);
        return !column ||
               column.transform(index) == schema.RowidAlias().transform(index);
      })
      .value_or(false);
}

}  // namespace

Merged::Merged(sqlextpp::Sqlite3 db, ConfigId configId, const Names& names)
    : db_(db),
      loose_(db, configId),
      tracks_loose_(loose_.Tracks(names.Table)),
      idle_groups_sql_(FormatIdleGroupsSql(
          tracks_loose_, configId, names.Table.Quoted(), names.Group.Quoted(),
          names.Order.Quoted(), names.Counter.Quoted(), names.Inline.Quoted(),
          PackablePredicate(names.Inline), Chunks{db, configId}.Name(),
          Chunk::kMaxDecodedBytes, loose_.Name(),
          std::numeric_limits<std::int64_t>::min())),
      idle_groups_in_tier_sql_(fmt::format(
          kIdleGroupsInTierSql, Chunks{db, configId}.Name(),
          names.Table.Quoted(), names.Group.Quoted(), names.Counter.Quoted())),
      packed_orders_sql_(fmt::format(kPackedOrdersSql, names.Table.Quoted(),
                                     names.Group.Quoted(), names.Order.Quoted(),
                                     names.Inline.Quoted(), kPackedMarker)),
      any_sql_(fmt::format(kAnySql, names.Table.Quoted())),
      census_sql_(fmt::format(kCensusSql, Chunks{db, configId}.Name(),
                              names.Table.Quoted(), names.Group.Quoted(),
                              names.Order.Quoted(), names.Inline.Quoted(),
                              kPackedMarker)),
      inline_rows_sql_(fmt::format(
          kInlineRowsSql, configId, names.Table.Quoted(), names.Group.Quoted(),
          names.Order.Quoted(), names.Inline.Quoted(),
          PackablePredicate(names.Inline), Chunk::kMaxDecodedBytes)),
      mark_packed_sql_(fmt::format(
          kMarkPackedSql, configId, names.Table.Quoted(), names.Group.Quoted(),
          names.Order.Quoted(), names.Inline.Quoted(),
          PackablePredicate(names.Inline), kPackedMarker)),
      mark_row_packed_sql_(fmt::format(
          kMarkRowPackedSql, names.Table.Quoted(), names.Group.Quoted(),
          names.Order.Quoted(), names.Inline.Quoted(),
          PackablePredicate(names.Inline), kPackedMarker)),
      mark_tried_sql_(fmt::format(
          kMarkTriedSql, configId, names.Table.Quoted(), names.Group.Quoted(),
          names.Order.Quoted(), names.Counter.Quoted(),
          PackablePredicate(names.Inline), loose_.Name(), kEveryOrder)),
      forget_tried_sql_(fmt::format(
          kForgetTriedSql, loose_.Name(), names.Table.Quoted(),
          names.Group.Quoted(), names.Order.Quoted(), names.Inline.Quoted())) {}

auto Merged::InlineColumn(std::string_view column) -> sqlextpp::Identifier {
  return sqlextpp::Identifier{fmt::format("{}_inline", column)};
}

auto Merged::PackablePredicate(const sqlextpp::Identifier& inlineColumn)
    -> std::string {
  return fmt::format(kPackablePredicate, inlineColumn.Quoted(), kPackedMarker);
}

void Merged::CreateObjects(sqlextpp::Sqlite3 db, ConfigId configId,
                           const Names& names) {
  const std::string counter = IsColumn(db, names.Table, names.Counter)
                                  ? fmt::format(", {}", names.Counter.Quoted())
                                  : std::string{};
  db.Exec(fmt::format(kCreateObjectsSql, configId, names.Table.Quoted(),
                      names.Group.Quoted(), names.Order.Quoted(),
                      names.Inline.Quoted(), kPackedMarker,
                      Dead{db, configId}.Name(), Chunks{db, configId}.Name(),
                      PackablePredicate(names.Inline), names.Column.Quoted(),
                      counter, IsRowid(db, names.Table, names.Counter) ? 1 : 0,
                      names.Counter.Quoted(), Checkpoints{db, configId}.Name(),
                      kHalvesEnd)
              .c_str());
}

auto Merged::HasObjects(sqlextpp::Sqlite3 db, ConfigId configId,
                        const sqlextpp::Identifier& table) -> bool {
  auto objects = db.Prepare(fmt::format(kObjectsSql, configId));
  auto found = objects.Open(table);
  return found.Step() && found.Int(0) >= kObjects;
}

auto Merged::CurrentNames(sqlextpp::Sqlite3 db, ConfigId configId, Names stored)
    -> Names {
  const auto index = fmt::format("_smolqlite_{}_names", configId);
  auto current = db.Prepare(kCurrentNamesSql);
  auto found = current.Open(index);
  if (!found.Step()) {
    return stored;
  }

  const auto name =
      [&found](NameColumn column,
               sqlextpp::Identifier& fallback) -> sqlextpp::Identifier {
    return found.Text(std::to_underlying(column))
        .transform([](std::string_view text) -> sqlextpp::Identifier {
          return sqlextpp::Identifier{std::string{text}};
        })
        .value_or(std::move(fallback));
  };

  return {
      .Table = name(NameColumn::kTable, stored.Table),
      .Column = name(NameColumn::kColumn, stored.Column),
      .Inline = name(NameColumn::kInline, stored.Inline),
      .Group = name(NameColumn::kGroup, stored.Group),
      .Order = name(NameColumn::kOrder, stored.Order),
      .Counter = name(NameColumn::kCounter, stored.Counter),
  };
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

auto Merged::IdleGroupsInTier(TierId tier,
                              const Checkpoints::Checkpoint& cutoff) const
    -> sqlextpp::Select<sqlextpp::AnyValue> {
  return {
      db_,
      idle_groups_in_tier_sql_,
      [](const sqlextpp::Cursor& row) -> sqlextpp::AnyValue {
        return row.Any(0).value();
      },
      tier.Value,
      static_cast<std::int64_t>(cutoff.Time.time_since_epoch().count()),
      cutoff.Counter.View(),
  };
}

auto Merged::Empty() const -> bool {
  return !db_.Prepare(any_sql_).Open().Step();
}

auto Merged::CensusOf(const Sweep::Round& round) const
    -> sqlextpp::Select<Census> {
  return {
      db_,
      census_sql_,
      [](const sqlextpp::Cursor& row) -> Census {
        return {
            .ChunkId = row.Int(0),
            .Group = row.Any(1).value(),
            .RowCount = row.Any(2).transform(
                [&row](const sqlextpp::AnyValue&) -> std::int64_t {
                  return row.Int(2);
                }),
            .Packed = row.Int(3),
        };
      },
      round.After,
      round.Through,
  };
}

Merged::Writer::Writer(const Merged& table)
    : table_(table),
      inline_rows_(table.db_.Prepare(table.inline_rows_sql_)),
      mark_packed_(table.db_.Prepare(table.mark_packed_sql_)) {}

Merged::Writer::RowMarker::RowMarker(const Merged& table)
    : Update(table.db_.Prepare(table.mark_row_packed_sql_)) {}

Merged::Writer::TriedMarker::TriedMarker(const Merged& table)
    : Upsert([&table] -> sqlextpp::Query {
        if (!table.tracks_loose_) {
          table.loose_.Create();
          table.loose_.Clear();
          sqlextpp::Sqlite3{table.db_}.Exec(table.forget_tried_sql_.c_str());
        }
        return table.db_.Prepare(table.mark_tried_sql_);
      }()) {}

auto Merged::Writer::InlineRows(const IdleGroup& idle)
    -> sqlextpp::Select<InlineRow>::Rows {
  return sqlextpp::Select<InlineRow>::Rows{
      inline_rows_.Open(idle.Group, idle.FromOrder),
      [](const sqlextpp::Cursor& row) -> InlineRow {
        return {
            .Order = row.Int(0),
            .Type = row.Int(2) != 0 ? sqlextpp::StorageClass::kText
                                    : sqlextpp::StorageClass::kBlob,
            .Bytes = row.Blob(1),
        };
      },
  };
}

void Merged::Writer::MarkPacked(const sqlextpp::AnyValue& group,
                                Chunks::Range orders) {
  if (orders.First == orders.Last) {
    auto& marker = row_marker_ ? *row_marker_ : row_marker_.emplace(table_);
    marker.Update.Open(group, orders.First).Exec();
    return;
  }

  mark_packed_.Open(group, orders.First, orders.Last).Exec();
}

void Merged::Writer::MarkTried(const sqlextpp::AnyValue& group,
                               std::int64_t throughOrder) {
  auto& marker = tried_marker_ ? *tried_marker_ : tried_marker_.emplace(table_);
  marker.Upsert.Open(group, throughOrder).Exec();
}

Merged::Rewriter::Rewriter(const Merged& table)
    : packed_orders_(table.db_.Prepare(table.packed_orders_sql_)) {}

auto Merged::Rewriter::PackedOrders(const sqlextpp::AnyValue& group,
                                    Chunks::Range orders)
    -> sqlextpp::Select<std::int64_t>::Rows {
  return sqlextpp::Select<std::int64_t>::Rows{
      packed_orders_.Open(group, orders.First, orders.Last),
      [](const sqlextpp::Cursor& row) -> std::int64_t { return row.Int(0); },
  };
}

}  // namespace smolqlite::tables
