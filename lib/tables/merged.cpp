#include "merged.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>

#include "dead.hpp"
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

constexpr std::string_view kCreateObjectsSql = R"(
CREATE INDEX IF NOT EXISTS main._smolqlite_{0}_inline ON {1}({2}, {3})
WHERE {8};
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_delete AFTER DELETE ON {1}
WHEN OLD.{4} IS {5}
BEGIN
  INSERT INTO {6}(grp, ord) VALUES (OLD.{2}, OLD.{3});
END;
CREATE TRIGGER IF NOT EXISTS main._smolqlite_{0}_update AFTER UPDATE OF {4} ON {1}
WHEN OLD.{4} IS {5} AND NEW.{4} IS NOT {5}
BEGIN
  INSERT INTO {6}(grp, ord) VALUES (OLD.{2}, OLD.{3});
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
END;)";

constexpr std::ptrdiff_t kObjects =
    std::ranges::distance(
        std::views::split(kCreateObjectsSql, std::string_view{"CREATE "})) -
    1;

constexpr std::string_view kObjectsSql = R"(
SELECT count(*) FROM main.sqlite_schema
 WHERE type IN ('index', 'trigger') AND tbl_name = ?1 COLLATE NOCASE
   AND name GLOB '_smolqlite_{0}_*')";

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

void Merged::CreateObjects(sqlextpp::Sqlite3 db, std::int64_t configId,
                           const sqlextpp::Identifier& table,
                           const sqlextpp::Identifier& column,
                           const Columns& columns) {
  db.Exec(std::format(kCreateObjectsSql, configId, table.Quoted(),
                      columns.Group.Quoted(), columns.Order.Quoted(),
                      columns.Inline.Quoted(), kPackedMarker,
                      Dead{db, configId}.Name(), Chunks{db, configId}.Name(),
                      PackablePredicate(columns.Inline), column.Quoted())
              .c_str());
}

auto Merged::HasObjects(sqlextpp::Sqlite3 db, std::int64_t configId,
                        const sqlextpp::Identifier& table) -> bool {
  auto objects = db.Prepare(std::format(kObjectsSql, configId));
  auto found = objects.Open(table);
  return found.Step() && found.Int(0) >= kObjects;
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
