#include "column.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "../json.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/schema.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/transaction.hpp"
#include "sqlextpp/utils.hpp"

namespace smolqlite::fxns {

namespace {

constexpr std::string_view kGroup = "group";
constexpr std::string_view kOrder = "order";
constexpr std::string_view kCounter = "counter";
constexpr std::string_view kTiers = "tiers";
constexpr std::array kOptionKeys = {kGroup, kOrder, kCounter, kTiers};

constexpr std::string_view kIdleTimeMs = "idle_time_ms";
constexpr std::string_view kChunkSizeBytes = "chunk_size_bytes";
constexpr std::string_view kLevel = "level";
constexpr std::array kTierKeys = {kIdleTimeMs, kChunkSizeBytes, kLevel};

constexpr auto kMaxIdleTimeMs =
    static_cast<std::uint64_t>(std::chrono::milliseconds::max().count());

constexpr std::string_view kRowid = "rowid";
constexpr std::string_view kInlineColumnName = "{}_inline";

constexpr const char* kCreateConfigSql = R"(
CREATE TABLE IF NOT EXISTS main._merge_config(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  tbl TEXT NOT NULL COLLATE NOCASE,
  col TEXT NOT NULL COLLATE NOCASE,
  options TEXT NOT NULL,
  format INTEGER NOT NULL,
  UNIQUE (tbl, col)))";

constexpr std::string_view kMergedSelectSql =
    "SELECT id FROM main._merge_config WHERE tbl = ?1 AND col = ?2";

constexpr std::string_view kInsertConfigSql = R"(
INSERT INTO main._merge_config(tbl, col, options, format)
VALUES (?1, ?2, ?3, 1)
RETURNING id)";

constexpr std::string_view kSchemaEntriesSql = R"(
SELECT 'main', type, name, sql FROM main.sqlite_schema
 WHERE NOT (type = 'table' AND name = ?1)
UNION ALL
SELECT 'temp', type, name, sql FROM temp.sqlite_schema
 ORDER BY 1, 2, 3)";

constexpr std::string_view kTableMentionsSql = R"(
SELECT (length(sql) - length(replace(sql, ?2, ''))) / length(?2)
  FROM main.sqlite_schema WHERE type = 'table' AND name = ?1)";

struct SchemaEntry {
  std::string Schema;
  std::string Type;
  std::string Name;
  std::optional<std::string> Sql;

  [[nodiscard]] auto operator==(const SchemaEntry&) const -> bool = default;
};

using ColumnRef = std::reference_wrapper<const sqlextpp::ColumnSchema>;

struct Rowid {};

struct Target {
  const sqlextpp::TableSchema& Table;
  const sqlextpp::ColumnSchema& Merged;
  const sqlextpp::ColumnSchema& Group;
  const sqlextpp::ColumnSchema& Order;
  std::variant<Rowid, ColumnRef> Counter;

  [[nodiscard]] static auto Resolve(const sqlextpp::TableSchema& table,
                                    std::string_view column,
                                    const MergeColumn::Options& options)
      -> Target {
    if (table.Kind != sqlextpp::TableKind::kTable) {
      throw UnsupportedTable{table, "its type is '{}', not 'table'",
                             sqlextpp::PragmaName(table.Kind)};
    }

    const auto require =
        [&table](std::string_view name) -> const sqlextpp::ColumnSchema& {
      const auto found = table.Column(name);
      if (!found) {
        throw UnsupportedTable{table, "no column named {}", name};
      }

      return *found;
    };

    const auto read_counter = [&] -> std::variant<Rowid, ColumnRef> {
      if (const auto found = table.Column(options.Counter)) {
        return std::cref(*found);
      }

      if (sqlextpp::EqualsNoCase(options.Counter, kRowid)) {
        return Rowid{};
      }

      throw UnsupportedTable{table, "no column named {}", options.Counter};
    };

    const Target target{
        .Table = table,
        .Merged = require(column),
        .Group = require(options.Group),
        .Order = require(options.Order),
        .Counter = read_counter(),
    };
    target.RejectUnsupported();

    return target;
  }

 private:
  void RejectUnsupported() const {
    const auto alias = Table.RowidAlias();
    const auto is_rowid = [&alias](const sqlextpp::ColumnSchema& key) -> bool {
      return alias.has_value() && alias->Idx == key.Idx;
    };

    if (Merged.Idx == Group.Idx || Merged.Idx == Order.Idx) {
      throw UnsupportedTable{Table, "{} is also the group or order column",
                             Merged.Name};
    }

    if (Group.Idx == Order.Idx) {
      throw UnsupportedTable{Table, "group and order are both {}", Group.Name};
    }

    if (Merged.IsGenerated()) {
      throw UnsupportedTable{
          Table, "{} is a generated column, so it stores nothing to merge",
          Merged.Name};
    }

    if (Merged.NotNull) {
      throw UnsupportedTable{Table,
                             "{} is NOT NULL, but merged rows store NULL in it",
                             Merged.Name};
    }

    if (Merged.PrimaryKeyPosition.has_value()) {
      throw UnsupportedTable{Table, "{} is part of the primary key",
                             Merged.Name};
    }

    if (const auto inline_column = std::format(kInlineColumnName, Merged.Name);
        Table.Column(inline_column)) {
      throw UnsupportedTable{Table, "a column named {} already exists",
                             inline_column};
    }

    const std::array<ColumnRef, 2> keys = {Group, Order};
    const auto* const nullable = std::ranges::find_if(
        keys, [&is_rowid](const sqlextpp::ColumnSchema& key) -> bool {
          return !key.NotNull && !is_rowid(key);
        });

    if (nullable != keys.end()) {
      throw UnsupportedTable{Table,
                             "{} allows NULL; group and order must be NOT NULL",
                             nullable->get().Name};
    }

    if (!Table.EnforcesUnique(std::array{Group.Idx, Order.Idx})) {
      throw UnsupportedTable{
          Table,
          "({1}, {2}) is not unique; run CREATE UNIQUE INDEX {0}_{1}_{2} ON "
          "{0}({1}, {2})",
          Table.Name,
          Group.Name,
          Order.Name,
      };
    }

    if (std::holds_alternative<Rowid>(Counter) && Table.WithoutRowid) {
      throw UnsupportedTable{Table,
                             "it is WITHOUT ROWID; set \"counter\" to a column "
                             "that only increases"};
    }

    if (const auto* column = std::get_if<ColumnRef>(&Counter);
        column != nullptr && column->get().Idx == Merged.Idx) {
      throw UnsupportedTable{Table, "counter cannot be {}, the merged column",
                             Merged.Name};
    }
  }
};

}  // namespace

auto MergeColumn::Options::FromJson(std::string_view json) -> Options {
  const auto read_tier = [](const json::Object& object) -> Tier {
    object.RequireKeys(kTierKeys);
    return {
        .IdleTime =
            std::chrono::milliseconds{
                static_cast<std::chrono::milliseconds::rep>(
                    object.BoundedField<std::uint64_t>(kIdleTimeMs, 0,
                                                       kMaxIdleTimeMs))},
        .ChunkSizeBytes =
            static_cast<std::size_t>(object.BoundedField<std::uint64_t>(
                kChunkSizeBytes, Tier::kMinSizeBytes, Tier::kMaxSizeBytes)),
        .Level = static_cast<std::int8_t>(object.BoundedField<std::uint64_t>(
            kLevel, Tier::kMinLevel, Tier::kMaxLevel)),
    };
  };

  const auto reject_unordered_tiers = [](const json::Array& array,
                                         std::span<const Tier> tiers) -> void {
    const auto objects =
        array | std::views::transform(&json::Value::As<json::Object>);

    for (const auto& [previous, current] :
         std::views::zip(objects, tiers) | std::views::pairwise) {
      const auto& [previous_object, previous_tier] = previous;
      const auto& [object, tier] = current;

      if (tier.IdleTime <= previous_tier.IdleTime) {
        throw json::Error{
            object.Path(kIdleTimeMs),
            "expected more than {} ({}), got {}",
            previous_object.Path(kIdleTimeMs),
            previous_tier.IdleTime.count(),
            tier.IdleTime.count(),
        };
      }

      if (tier.ChunkSizeBytes < previous_tier.ChunkSizeBytes) {
        throw json::Error{
            object.Path(kChunkSizeBytes),
            "expected at least {} ({}), got {}",
            previous_object.Path(kChunkSizeBytes),
            previous_tier.ChunkSizeBytes,
            tier.ChunkSizeBytes,
        };
      }
    }
  };

  const auto read_tiers = [&read_tier, &reject_unordered_tiers](
                              const json::Array& array) -> std::vector<Tier> {
    if (array.Size() == 0 || array.Size() > kMaxTiers) {
      throw json::Error{
          array.Path(),
          "expected between 1 and {} entries, got {}",
          kMaxTiers,
          array.Size(),
      };
    }

    auto tiers = array | std::views::transform(&json::Value::As<json::Object>) |
                 std::views::transform(read_tier) |
                 std::ranges::to<std::vector>();
    reject_unordered_tiers(array, tiers);
    return tiers;
  };

  try {
    const json::Document doc = json::Document::Parse(json);
    const auto root = doc.Root<json::Object>();
    root.RequireKeys(kOptionKeys);
    return {
        .Group = root.Field<sqlextpp::Identifier>(kGroup),
        .Order = root.Field<sqlextpp::Identifier>(kOrder),
        .Counter =
            root.Field<std::optional<sqlextpp::Identifier>>(kCounter).value_or(
                sqlextpp::Identifier{std::string{kDefaultCounter}}),
        .Tiers = root.Field<std::optional<json::Array>>(kTiers)
                     .transform(read_tiers)
                     .value_or(std::ranges::to<std::vector>(kDefaultTiers)),
    };
  } catch (const json::Error& err) {
    throw sqlextpp::exception::InvalidFunctionArgument{kName, "options_json",
                                                       err.what()};
  }
}

auto MergeColumn::Options::ToJson() const -> std::string {
  json::Writer writer;

  const auto write_tier = [&writer](const Tier& tier) -> json::Writer::Value {
    const auto idle_time_ms = static_cast<std::uint64_t>(tier.IdleTime.count());
    return writer.Object({
        {kIdleTimeMs, writer.Number(idle_time_ms)},
        {kChunkSizeBytes, writer.Number(tier.ChunkSizeBytes)},
        {kLevel, writer.Number(static_cast<std::uint64_t>(tier.Level))},
    });
  };

  return writer.Write(writer.Object({
      {kGroup, writer.String(Group)},
      {kOrder, writer.String(Order)},
      {kCounter, writer.String(Counter)},
      {kTiers, writer.Array(Tiers | std::views::transform(write_tier))},
  }));
}

auto MergeColumn::operator()(
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    sqlextpp::Context& ctx, std::string_view table, std::string_view column,
    std::string_view options_json) const -> std::string_view {
  auto db = ctx.Db();
  if (const auto writer = db.ActiveWriter()) {
    throw sqlextpp::exception::WriteInProgress{kName, *writer};
  }

  if (!db.DbConfig(sqlextpp::db_config::kEnableTrigger)) {
    throw TriggersNotEnabled{};
  }

  const auto options = Options::FromJson(options_json);

  sqlextpp::Transaction transaction{db};

  const auto schema = sqlextpp::TableSchema::FromDb(db, "main", table);
  if (!schema) {
    throw UnsupportedTable{table, "no such table"};
  }

  db.Exec(kCreateConfigSql);
  if (auto merged = db.Prepare(kMergedSelectSql);
      merged.Bind(schema->Name, column).Step()) {
    throw UnsupportedTable{*schema,
                           "{} is already merged (_merge_config id {})", column,
                           merged.Int(0)};
  }

  const auto target = Target::Resolve(*schema, column, options);

  const auto insert_config = [&db, &target, &options] -> std::int64_t {
    const std::string stored_options = options.ToJson();
    auto insert = db.Prepare(kInsertConfigSql);
    if (!insert.Bind(target.Table.Name, target.Merged.Name, stored_options)
             .Step()) {
      throw UnsupportedTable{target.Table,
                             "a trigger on _merge_config ignored the insert"};
    }

    return insert.Int(0);
  };

  const std::int64_t config_id = insert_config();

  const std::string inline_column = sqlextpp::QuoteIdentifier(
      std::format(kInlineColumnName, target.Merged.Name));

  const auto read_entries = [&db, &target] -> std::vector<SchemaEntry> {
    const auto read_entry = [](const sqlextpp::Query& row) -> SchemaEntry {
      return {
          .Schema = std::string{row.Text(0).value_or("")},
          .Type = std::string{row.Text(1).value_or("")},
          .Name = std::string{row.Text(2).value_or("")},
          .Sql = row.Text(3).transform([](std::string_view sql) -> std::string {
            return std::string{sql};
          }),
      };
    };

    auto query = db.Prepare(kSchemaEntriesSql);
    return query.Bind(target.Table.Name).Rows() |
           std::views::transform(read_entry) | std::ranges::to<std::vector>();
  };

  const auto count_mentions = [&db, &target, &inline_column] -> std::int64_t {
    auto query = db.Prepare(kTableMentionsSql);
    if (!query.Bind(target.Table.Name, inline_column).Step()) {
      throw UnsupportedTable{target.Table, "no such table"};
    }

    return query.Int(0);
  };

  const auto entries_before = read_entries();
  const auto mentions_before = count_mentions();

  db.Exec(std::format("ALTER TABLE main.{} RENAME COLUMN {} TO {}",
                      sqlextpp::QuoteIdentifier(target.Table.Name),
                      sqlextpp::QuoteIdentifier(target.Merged.Name),
                      inline_column)
              .c_str());

  const auto entries_after = read_entries();
  const auto changed = std::ranges::mismatch(entries_before, entries_after).in1;
  if (changed != entries_before.end()) {
    throw UnsupportedTable{target.Table,  "{} {}.{} uses {}",
                           changed->Type, changed->Schema,
                           changed->Name, target.Merged.Name};
  }

  if (count_mentions() != mentions_before + 1) {
    throw UnsupportedTable{
        target.Table,
        "{} is used by a generated column, constraint or foreign key",
        target.Merged.Name};
  }

  const std::string type =
      target.Merged.Type
          .transform([](std::string_view type) -> std::string {
            return std::format(" {}", sqlextpp::QuoteIdentifier(type));
          })
          .value_or("");
  const std::string collation =
      target.Merged.Collation
          .transform([](std::string_view collation) -> std::string {
            return std::format(" COLLATE {}",
                               sqlextpp::QuoteIdentifier(collation));
          })
          .value_or("");

  db.Exec(std::format("ALTER TABLE main.{} ADD COLUMN {}{}{} GENERATED ALWAYS "
                      "AS (_merge_read({}, {}, {}, {})) VIRTUAL",
                      sqlextpp::QuoteIdentifier(target.Table.Name),
                      sqlextpp::QuoteIdentifier(target.Merged.Name), type,
                      collation, config_id, inline_column,
                      sqlextpp::QuoteIdentifier(target.Group.Name),
                      sqlextpp::QuoteIdentifier(target.Order.Name))
              .c_str());

  std::move(transaction).Commit();

  return "";
}

}  // namespace smolqlite::fxns
