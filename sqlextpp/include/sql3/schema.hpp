#ifndef SQLEXTPP_SQL3_SCHEMA_HPP
#define SQLEXTPP_SQL3_SCHEMA_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sqlextpp/sql3/identifier.hpp"

namespace sqlextpp {

struct Sqlite3;

enum class TableKind : std::uint8_t { kTable, kView, kVirtual, kShadow };

enum class ColumnKind : std::uint8_t {
  kOrdinary,
  kHidden,
  kGeneratedVirtual,
  kGeneratedStored,
};

enum class IndexOrigin : std::uint8_t { kCreateIndex, kUnique, kPrimaryKey };

/// The word `pragma_table_list` uses for `kind`.
[[nodiscard]] constexpr auto PragmaName(TableKind kind) noexcept
    -> std::string_view {
  switch (kind) {
    case TableKind::kTable:
      return "table";
    case TableKind::kView:
      return "view";
    case TableKind::kVirtual:
      return "virtual";
    case TableKind::kShadow:
      return "shadow";
  }

  std::unreachable();
}

struct ColumnIdx {
  std::size_t Value;

  [[nodiscard]] static constexpr auto FromCid(std::int64_t cid) noexcept
      -> std::optional<ColumnIdx> {
    return cid >= 0 ? std::optional{ColumnIdx{static_cast<std::size_t>(cid)}}
                    : std::nullopt;
  }

  [[nodiscard]] constexpr auto operator==(const ColumnIdx&) const noexcept
      -> bool = default;
};

struct ColumnSchema {
  ColumnIdx Idx;
  Identifier Name;
  std::optional<std::string> Type;
  std::optional<std::string> Collation;
  bool NotNull;
  std::optional<std::size_t> PrimaryKeyPosition;
  ColumnKind Kind;

  [[nodiscard]] constexpr auto IsGenerated() const noexcept -> bool {
    return Kind == ColumnKind::kGeneratedVirtual ||
           Kind == ColumnKind::kGeneratedStored;
  }
};

using ColumnRef = std::reference_wrapper<const ColumnSchema>;

struct IndexKey {
  /// `std::nullopt` for an expression.
  std::optional<ColumnIdx> Column;
  std::string Collation;
};

struct IndexSchema {
  std::string Name;
  IndexOrigin Origin;
  bool Unique;
  bool Partial;
  std::vector<IndexKey> Keys;
};

struct ForeignKeySchema {
  std::string Parent;
  std::vector<ColumnIdx> Columns;
};

struct TableSchema {
  std::string Schema;
  Identifier Name;
  TableKind Kind;
  bool WithoutRowid;
  bool Strict;
  std::vector<ColumnSchema> Columns;
  std::vector<IndexSchema> Indexes;
  std::vector<ForeignKeySchema> ForeignKeys;

  [[nodiscard]] static auto FromDb(const Sqlite3& db, std::string_view schema,
                                   std::string_view table)
      -> std::optional<TableSchema>;

  [[nodiscard]] auto Column(std::string_view name) const noexcept
      -> std::optional<ColumnRef>;

  [[nodiscard]] auto RowidAlias() const noexcept -> std::optional<ColumnRef>;

  [[nodiscard]] auto EnforcesUnique(
      std::span<const ColumnIdx> columns) const noexcept -> bool;
};

struct SchemaObject {
  std::string Schema;
  std::string Type;
  std::string Name;
  std::optional<std::string> Sql;
};

struct SchemaChange {
  const SchemaObject& Before;
  const SchemaObject& After;
};

struct DatabaseSchema {
  std::vector<SchemaObject> Objects;

  [[nodiscard]] static auto FromDb(const Sqlite3& db) -> DatabaseSchema;

  [[nodiscard]] auto Changed(const DatabaseSchema& after) const
      -> std::vector<SchemaChange>;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_SCHEMA_HPP
