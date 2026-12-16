#include "sqlextpp/sql3/schema.hpp"

#include <sqlite3ext.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/utils.hpp"

namespace sqlextpp {

namespace {

constexpr std::string_view kTableSql = R"(
SELECT schema, name, type, wr, strict FROM pragma_table_list(?2)
 WHERE schema = ?1 COLLATE NOCASE)";

constexpr std::string_view kColumnsSql = R"(
SELECT cid, name, type, "notnull", pk, hidden FROM pragma_table_xinfo(?2, ?1))";

constexpr std::string_view kIndexesSql = R"(
SELECT name, origin, "unique", partial FROM pragma_index_list(?2, ?1)
 ORDER BY seq)";

constexpr std::string_view kIndexKeysSql = R"(
SELECT cid, coll FROM pragma_index_xinfo(?2, ?1) WHERE key ORDER BY seqno)";

constexpr std::string_view kForeignKeysSql = R"(
SELECT id, "table" FROM pragma_foreign_key_list(?2, ?1) WHERE seq = 0
 ORDER BY id)";

constexpr std::string_view kForeignKeyColumnsSql = R"(
SELECT xinfo.cid FROM pragma_foreign_key_list(?2, ?1) AS fk
  JOIN pragma_table_xinfo(?2, ?1) AS xinfo ON xinfo.name = fk."from" COLLATE NOCASE
 WHERE fk.id = ?3 ORDER BY fk.seq)";

constexpr std::string_view kDatabasesSql =
    "SELECT name FROM pragma_database_list ORDER BY seq";

constexpr std::string_view kObjectsSql =
    "SELECT type, name, sql FROM {}.sqlite_schema ORDER BY type, name";

constexpr std::array kTableKinds = {
    TableKind::kTable,
    TableKind::kView,
    TableKind::kVirtual,
    TableKind::kShadow,
};

[[nodiscard]] auto ParseTableKind(std::string_view type) -> TableKind {
  // libc++ returns T* for std::array::iterator and msvc uses a custom type
  // NOLINTNEXTLINE(readability-qualified-auto)
  const auto kind = std::ranges::find(kTableKinds, type, &PragmaName);
  if (kind == kTableKinds.end()) {
    throw exception::UnknownPragmaValue{"pragma_table_list.type", type};
  }

  return *kind;
}

[[nodiscard]] auto ParseColumnKind(std::int64_t hidden) -> ColumnKind {
  switch (hidden) {
    case 0:
      return ColumnKind::kOrdinary;
    case 1:
      return ColumnKind::kHidden;
    case 2:
      return ColumnKind::kGeneratedVirtual;
    case 3:
      return ColumnKind::kGeneratedStored;
    default:
      throw exception::UnknownPragmaValue{"pragma_table_xinfo.hidden", hidden};
  }
}

[[nodiscard]] auto ParseIndexOrigin(std::string_view origin) -> IndexOrigin {
  if (origin == "c") {
    return IndexOrigin::kCreateIndex;
  }

  if (origin == "u") {
    return IndexOrigin::kUnique;
  }

  if (origin == "pk") {
    return IndexOrigin::kPrimaryKey;
  }

  throw exception::UnknownPragmaValue{"pragma_index_list.origin", origin};
}

[[nodiscard]] auto ParseColumnIdx(std::int64_t cid) -> ColumnIdx {
  const auto column = ColumnIdx::FromCid(cid);
  if (!column) {
    throw exception::UnknownPragmaValue{"pragma_table_xinfo.cid", cid};
  }

  return *column;
}

}  // namespace

auto TableSchema::FromDb(const Sqlite3& db, std::string_view schema,
                         std::string_view table) -> std::optional<TableSchema> {
  auto table_list = db.Prepare(kTableSql);
  auto list = table_list.Open(schema, table);
  if (!list.Step()) {
    return std::nullopt;
  }

  std::string schema_name{list.Text(0).value_or(schema)};
  std::string name{list.Text(1).value_or(table)};
  const TableKind kind = ParseTableKind(list.Text(2).value_or(""));
  const bool has_collations =
      kind == TableKind::kTable || kind == TableKind::kShadow;

  const auto collation = [&](const std::string& column) -> std::string {
    const char* found = nullptr;
    ConsumeSqliteError(db.inner_, sqlite3_table_column_metadata(
                                      db.inner_, schema_name.c_str(),
                                      name.c_str(), column.c_str(), nullptr,
                                      &found, nullptr, nullptr, nullptr));
    return found;
  };

  const auto read_columns = [&] -> std::vector<ColumnSchema> {
    enum Field : std::uint8_t { kIdx, kName, kType, kNotNull, kKey, kHidden };

    const auto read_column = [&](const Cursor& row) -> ColumnSchema {
      std::string column{row.Text(kName).value_or("")};
      auto column_collation =
          has_collations ? std::optional{collation(column)} : std::nullopt;
      const std::string_view type = row.Text(kType).value_or("");
      const std::int64_t key_position = row.Int(kKey);

      return {
          .Idx = ParseColumnIdx(row.Int(kIdx)),
          .Name = Identifier{std::move(column)},
          .Type =
              type.empty() ? std::nullopt : std::optional<std::string>{type},
          .Collation = std::move(column_collation),
          .NotNull = row.Int(kNotNull) != 0,
          .PrimaryKeyPosition =
              key_position > 0
                  ? std::optional{static_cast<std::size_t>(key_position)}
                  : std::nullopt,
          .Kind = ParseColumnKind(row.Int(kHidden)),
      };
    };

    auto query = db.Prepare(kColumnsSql);
    return query.Open(schema_name, name) | std::views::transform(read_column) |
           std::ranges::to<std::vector>();
  };

  const auto read_indexes = [&] -> std::vector<IndexSchema> {
    auto keys = db.Prepare(kIndexKeysSql);

    const auto read_key = [](const Cursor& row) -> IndexKey {
      return {
          .Column = ColumnIdx::FromCid(row.Int(0)),
          .Collation = std::string{row.Text(1).value_or("")},
      };
    };

    const auto read_keys =
        [&keys, &schema_name,
         &read_key](std::string_view index) -> std::vector<IndexKey> {
      return keys.Open(schema_name, index) | std::views::transform(read_key) |
             std::ranges::to<std::vector>();
    };

    const auto read_index = [&](const Cursor& row) -> IndexSchema {
      std::string index{row.Text(0).value_or("")};
      auto index_keys = read_keys(index);
      return {
          .Name = std::move(index),
          .Origin = ParseIndexOrigin(row.Text(1).value_or("")),
          .Unique = row.Int(2) != 0,
          .Partial = row.Int(3) != 0,
          .Keys = std::move(index_keys),
      };
    };

    auto query = db.Prepare(kIndexesSql);
    return query.Open(schema_name, name) | std::views::transform(read_index) |
           std::ranges::to<std::vector>();
  };

  const auto read_foreign_keys = [&] -> std::vector<ForeignKeySchema> {
    auto columns = db.Prepare(kForeignKeyColumnsSql);

    const auto read_foreign_key = [&](const Cursor& row) -> ForeignKeySchema {
      return {
          .Parent = std::string{row.Text(1).value_or("")},
          .Columns =
              columns.Open(schema_name, name, row.Int(0)) |
              std::views::transform([](const Cursor& column) -> ColumnIdx {
                return ParseColumnIdx(column.Int(0));
              }) |
              std::ranges::to<std::vector>(),
      };
    };

    auto query = db.Prepare(kForeignKeysSql);
    return query.Open(schema_name, name) |
           std::views::transform(read_foreign_key) |
           std::ranges::to<std::vector>();
  };

  auto columns = read_columns();
  auto indexes = read_indexes();
  auto foreign_keys = read_foreign_keys();
  return TableSchema{
      .Schema = std::move(schema_name),
      .Name = Identifier{std::move(name)},
      .Kind = kind,
      .WithoutRowid = list.Int(3) != 0,
      .Strict = list.Int(4) != 0,
      .Columns = std::move(columns),
      .Indexes = std::move(indexes),
      .ForeignKeys = std::move(foreign_keys),
  };
}

auto TableSchema::Column(std::string_view name) const noexcept
    -> std::optional<ColumnRef> {
  const auto found =
      std::ranges::find_if(Columns, [name](const ColumnSchema& column) -> bool {
        return EqualsNoCase(column.Name, name);
      });

  if (found == Columns.end()) {
    return std::nullopt;
  }

  return *found;
}

auto TableSchema::RowidAlias() const noexcept -> std::optional<ColumnRef> {
  const bool has_rowid =
      (Kind == TableKind::kTable || Kind == TableKind::kShadow) &&
      !WithoutRowid;

  const auto in_key = [](const ColumnSchema& column) -> bool {
    return column.PrimaryKeyPosition.has_value();
  };

  const auto is_key_index = [](const IndexSchema& index) -> bool {
    return index.Origin == IndexOrigin::kPrimaryKey;
  };

  if (!has_rowid || std::ranges::count_if(Columns, in_key) != 1 ||
      std::ranges::any_of(Indexes, is_key_index)) {
    return std::nullopt;
  }

  return *std::ranges::find_if(Columns, in_key);
}

auto TableSchema::EnforcesUnique(
    std::span<const ColumnIdx> columns) const noexcept -> bool {
  const auto preserves_equality = [](std::string_view column,
                                     std::string_view index) -> bool {
    return EqualsNoCase(column, index) ||
           (EqualsNoCase(column, "BINARY") &&
            (EqualsNoCase(index, "NOCASE") || EqualsNoCase(index, "RTRIM")));
  };

  const auto enforces_column =
      [this, columns, &preserves_equality](const IndexKey& key) -> bool {
    if (!key.Column.has_value() ||
        !std::ranges::contains(columns, *key.Column)) {
      return false;
    }

    const auto column =
        std::ranges::find(Columns, *key.Column, &ColumnSchema::Idx);
    return column != Columns.end() && column->Collation.has_value() &&
           preserves_equality(*column->Collation, key.Collation);
  };

  const auto covers = [&enforces_column](const IndexSchema& index) -> bool {
    return index.Unique && !index.Partial &&
           std::ranges::all_of(index.Keys, enforces_column);
  };

  const auto alias = RowidAlias();
  return (alias.has_value() &&
          std::ranges::contains(columns, alias->get().Idx)) ||
         std::ranges::any_of(Indexes, covers);
}

auto DatabaseSchema::FromDb(const Sqlite3& db) -> DatabaseSchema {
  const auto read_objects =
      [&db](const Cursor& database) -> std::vector<SchemaObject> {
    const std::string schema{database.Text(0).value_or("")};
    const auto read_object = [&schema](const Cursor& row) -> SchemaObject {
      return {
          .Schema = schema,
          .Type = std::string{row.Text(0).value_or("")},
          .Name = std::string{row.Text(1).value_or("")},
          .Sql = row.Text(2).transform([](std::string_view sql) -> std::string {
            return std::string{sql};
          }),
      };
    };

    auto objects =
        db.Prepare(std::format(kObjectsSql, Identifier{schema}.Quoted()));
    return objects.Open() | std::views::transform(read_object) |
           std::ranges::to<std::vector>();
  };

  auto databases = db.Prepare(kDatabasesSql);
  return {
      .Objects = databases.Open() | std::views::transform(read_objects) |
                 std::views::join | std::ranges::to<std::vector>(),
  };
}

auto DatabaseSchema::Changed(const DatabaseSchema& after) const
    -> std::vector<SchemaChange> {
  const auto change =
      [&after](const SchemaObject& before) -> std::optional<SchemaChange> {
    const auto found = std::ranges::find_if(
        after.Objects, [&before](const SchemaObject& object) -> bool {
          return object.Schema == before.Schema && object.Type == before.Type &&
                 object.Name == before.Name;
        });
    if (found == after.Objects.end() || found->Sql == before.Sql) {
      return std::nullopt;
    }

    return SchemaChange{.Before = before, .After = *found};
  };

  const auto is_change = [](const std::optional<SchemaChange>& change) -> bool {
    return change.has_value();
  };

  const auto unwrap =
      [](const std::optional<SchemaChange>& change) -> SchemaChange {
    return *change;
  };

  return Objects | std::views::transform(change) |
         std::views::filter(is_change) | std::views::transform(unwrap) |
         std::ranges::to<std::vector>();
}

}  // namespace sqlextpp
