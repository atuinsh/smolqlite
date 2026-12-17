#include "column.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "smolqlite/json.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/ranges.hpp"
#include "sqlextpp/sql3/context.hpp"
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
constexpr std::string_view kCacheSizeBytes = "cache_size_bytes";
constexpr std::array kOptionKeys = {
    kGroup, kOrder, kCounter, kTiers, kCacheSizeBytes,
};

constexpr std::string_view kIdleTimeMs = "idle_time_ms";
constexpr std::string_view kChunkSizeBytes = "chunk_size_bytes";
constexpr std::string_view kLevel = "level";
constexpr std::array kTierKeys = {kIdleTimeMs, kChunkSizeBytes, kLevel};

[[nodiscard]] constexpr auto TierKey(Tier::Field field) -> std::string_view {
  switch (field) {
    case Tier::Field::kIdleTime:
      return kIdleTimeMs;
    case Tier::Field::kChunkSizeBytes:
      return kChunkSizeBytes;
    case Tier::Field::kLevel:
      return kLevel;
  }
  std::unreachable();
}

constexpr std::string_view kRowid = "rowid";

constexpr std::string_view kReservedPrefix = "_smolqlite_";

constexpr std::string_view kNonIntegerOrderSql =
    "SELECT typeof({1}) FROM main.{0} WHERE typeof({1}) IS NOT 'integer' "
    "LIMIT 1";

struct Rowid {};

struct Target {
  const sqlextpp::TableSchema& Table;
  const sqlextpp::ColumnSchema& Merged;
  const sqlextpp::ColumnSchema& Group;
  const sqlextpp::ColumnSchema& Order;
  std::variant<Rowid, sqlextpp::ColumnRef> Counter;

  [[nodiscard]] static auto Resolve(const sqlextpp::TableSchema& table,
                                    std::string_view column,
                                    const MergeColumn::Options& options)
      -> Target {
    if (sqlextpp::EqualsNoCase(
            std::string_view{table.Name}.substr(0, kReservedPrefix.size()),
            kReservedPrefix)) {
      throw UnsupportedTable{
          table, "the {} prefix is reserved for smolqlite's own tables",
          kReservedPrefix};
    }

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

    const auto read_counter = [&] -> std::variant<Rowid, sqlextpp::ColumnRef> {
      if (const auto found = table.Column(options.Counter)) {
        return *found;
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
      return alias.has_value() && alias->get().Idx == key.Idx;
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

    const auto holds_blobs = [](const std::string& type) -> bool {
      return sqlextpp::EqualsNoCase(type, "BLOB") ||
             sqlextpp::EqualsNoCase(type, "ANY");
    };

    if (Table.Strict && !Merged.Type.transform(holds_blobs).value_or(false)) {
      throw UnsupportedTable{
          Table,
          "{} is a STRICT {} column, so it cannot hold x'', which marks "
          "packed rows; declare it BLOB or ANY",
          Merged.Name, Merged.Type.value_or("")};
    }

    if (Merged.PrimaryKeyPosition.has_value()) {
      throw UnsupportedTable{Table, "{} is part of the primary key",
                             Merged.Name};
    }

    const auto is_unique_on_merged =
        [this](const sqlextpp::IndexSchema& index) -> bool {
      return index.Origin == sqlextpp::IndexOrigin::kUnique &&
             sqlextpp::Contains(index.Keys, std::optional{Merged.Idx},
                                &sqlextpp::IndexKey::Column);
    };

    if (std::ranges::any_of(Table.Indexes, is_unique_on_merged)) {
      throw UnsupportedTable{Table, "{} is UNIQUE which is not supported",
                             Merged.Name};
    }

    if (const auto reference = std::ranges::find_if(
            Table.ForeignKeys,
            [this](const sqlextpp::ForeignKeySchema& key) -> bool {
              return sqlextpp::Contains(key.Columns, Merged.Idx);
            });
        reference != Table.ForeignKeys.end()) {
      throw UnsupportedTable{Table,
                             "{} references {}, which packing breaks, since "
                             "every packed row holds x''",
                             Merged.Name, reference->Parent};
    }

    if (const auto inline_column = tables::Merged::InlineColumn(Merged.Name);
        Table.Column(inline_column)) {
      throw UnsupportedTable{Table, "a column named {} already exists",
                             inline_column};
    }

    const std::array<sqlextpp::ColumnRef, 2> keys = {Group, Order};
    // libc++ returns T* for std::array::iterator and msvc uses a custom type
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto nullable = std::ranges::find_if(
        keys, [&is_rowid](const sqlextpp::ColumnSchema& key) -> bool {
          return !key.NotNull && !is_rowid(key);
        });

    if (nullable != keys.end()) {
      throw UnsupportedTable{Table,
                             "{} allows NULL; group and order must be NOT NULL",
                             nullable->get().Name};
    }

    // libc++ returns T* for std::array::iterator and msvc uses a custom type
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto generated =
        std::ranges::find_if(keys, &sqlextpp::ColumnSchema::IsGenerated);

    if (generated != keys.end()) {
      throw UnsupportedTable{
          Table, "{} is generated; group and order cannot be generated columns",
          generated->get().Name};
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

    if (const auto* column = std::get_if<sqlextpp::ColumnRef>(&Counter);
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
    try {
      return {
          std::chrono::duration<std::uint64_t, std::milli>{
              object.Field<std::uint64_t>(kIdleTimeMs)},
          object.Field<std::uint64_t>(kChunkSizeBytes),
          object.Field<std::uint64_t>(kLevel),
      };
    } catch (const Tier::OutOfRange& err) {
      throw json::Error{object.Path(TierKey(err.Which)), "{}", err.what()};
    }
  };

  const auto reject_unordered_tiers = [](const json::Array& array,
                                         std::span<const Tier> tiers) -> void {
    auto objects = array.begin();

    for (const std::size_t index : std::views::iota(1UZ, tiers.size())) {
      const Tier& previous_tier = tiers[index - 1];
      const Tier& tier = tiers[index];
      const auto previous_object = (*objects).As<json::Object>();
      const auto object = (*++objects).As<json::Object>();

      if (tier.IdleTime() <= previous_tier.IdleTime()) {
        throw json::Error{
            object.Path(kIdleTimeMs),
            "expected more than {} ({}), got {}",
            previous_object.Path(kIdleTimeMs),
            previous_tier.IdleTime().count(),
            tier.IdleTime().count(),
        };
      }

      if (tier.ChunkSizeBytes() < previous_tier.ChunkSizeBytes()) {
        throw json::Error{
            object.Path(kChunkSizeBytes),
            "expected at least {} ({}), got {}",
            previous_object.Path(kChunkSizeBytes),
            previous_tier.ChunkSizeBytes(),
            tier.ChunkSizeBytes(),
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
                 std::views::transform(read_tier) | sqlextpp::ToVector{};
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
                     .value_or(std::vector(kDefaultTiers.begin(),
                                           kDefaultTiers.end())),
        .CacheSizeBytes = static_cast<std::size_t>(
            root.Field<std::optional<std::uint64_t>>(kCacheSizeBytes)
                .value_or(kDefaultCacheSizeBytes)),
    };
  } catch (const json::Error& err) {
    throw sqlextpp::exception::InvalidFunctionArgument{kName, "options_json",
                                                       err.what()};
  }
}

auto MergeColumn::Options::ToJson() const -> std::string {
  json::Writer writer;

  const auto write_tier = [&writer](const Tier& tier) -> json::Writer::Value {
    const auto idle_time_ms =
        static_cast<std::uint64_t>(tier.IdleTime().count());
    return writer.Object({
        {kIdleTimeMs, writer.Number(idle_time_ms)},
        {kChunkSizeBytes, writer.Number(tier.ChunkSizeBytes())},
        {kLevel, writer.Number(static_cast<std::uint64_t>(tier.Level()))},
    });
  };

  return writer.Write(writer.Object({
      {kGroup, writer.String(Group)},
      {kOrder, writer.String(Order)},
      {kCounter, writer.String(Counter)},
      {kTiers, writer.Array(Tiers | std::views::transform(write_tier))},
      {kCacheSizeBytes, writer.Number(CacheSizeBytes)},
  }));
}

void MergeColumn::operator()(
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    sqlextpp::Context& ctx, std::string_view table, std::string_view column,
    std::string_view options_json) const {
  auto db = ctx.Db();
  if (const auto writer = db.ActiveWriter()) {
    throw sqlextpp::exception::WriteInProgress{kName, *writer};
  }

  if (db.HasAttachedDbs()) {
    throw sqlextpp::exception::AttachedDb{kName};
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

  auto config = tables::Config::Create(db);
  config.RequireKnownFormats();
  if (const auto merged = config.Find(schema->Name, column)) {
    throw UnsupportedTable{*schema,
                           "{} is already merged (_smolqlite_config id {})",
                           column, *merged};
  }

  const auto target = Target::Resolve(*schema, column, options);

  const std::string table_name = target.Table.Name.Quoted();
  const std::string merged_column = target.Merged.Name.Quoted();
  const auto inline_name = tables::Merged::InlineColumn(target.Merged.Name);
  const std::string inline_column = inline_name.Quoted();
  const std::string group_column = target.Group.Name.Quoted();
  const std::string order_column = target.Order.Name.Quoted();

  auto non_integer =
      db.Prepare(std::format(kNonIntegerOrderSql, table_name, order_column));
  if (auto found = non_integer.Open(); found.Step()) {
    throw UnsupportedTable{target.Table,
                           "{} holds a {} value; order values must be integers",
                           target.Order.Name, found.Text(0).value_or("")};
  }

  const auto inserted = config.Insert(target.Table.Name, target.Merged.Name,
                                      inline_name, options.ToJson());
  if (!inserted) {
    throw UnsupportedTable{target.Table,
                           "a trigger on _smolqlite_config ignored the insert"};
  }

  const ConfigId config_id = *inserted;

  const auto before = sqlextpp::DatabaseSchema::FromDb(db);
  db.Exec(std::format("ALTER TABLE main.{} RENAME COLUMN {} TO {}", table_name,
                      merged_column, inline_column)
              .c_str());
  const auto after = sqlextpp::DatabaseSchema::FromDb(db);

  const auto is_table =
      [&target](const sqlextpp::SchemaChange& change) -> bool {
    return change.Before.Schema == "main" && change.Before.Type == "table" &&
           change.Before.Name == std::string_view{target.Table.Name};
  };

  const auto changes = before.Changed(after);
  if (const auto other = std::ranges::find_if_not(changes, is_table);
      other != changes.end()) {
    const auto& [schema, type, name, sql] = other->After;
    if (type == "table") {
      throw UnsupportedTable{target.Table, "table {}.{} uses {}", schema, name,
                             target.Merged.Name};
    }

    throw UnsupportedTable{
        target.Table, "{} {}.{} uses {}; drop it, merge, then create it again",
        type,         schema,
        name,         target.Merged.Name};
  }

  const auto mentions =
      [&inline_column](const sqlextpp::SchemaObject& object) -> std::ptrdiff_t {
    return std::ranges::distance(std::views::split(
               object.Sql.value_or(""), std::string_view{inline_column})) -
           1;
  };

  if (const auto table = std::ranges::find_if(changes, is_table);
      table == changes.end() ||
      mentions(table->After) != mentions(table->Before) + 1) {
    throw UnsupportedTable{
        target.Table,
        "{} is used by a generated column, constraint or foreign key",
        target.Merged.Name};
  }

  const std::string type =
      target.Merged.Type
          .transform([](const std::string& type) -> std::string {
            return std::format(" {}", sqlextpp::Identifier{type}.Quoted());
          })
          .value_or("");
  const std::string collation =
      target.Merged.Collation
          .transform([](const std::string& collation) -> std::string {
            return std::format(" COLLATE {}",
                               sqlextpp::Identifier{collation}.Quoted());
          })
          .value_or("");

  static_cast<void>(tables::Chunks::Create(db, config_id));
  static_cast<void>(tables::Dead::Create(db, config_id));
  static_cast<void>(tables::Checkpoints::Create(db, config_id));

  db.Exec(std::format("ALTER TABLE main.{} ADD COLUMN {}{}{} GENERATED ALWAYS "
                      "AS (_smolqlite_read({}, {}, {}, {})) VIRTUAL",
                      table_name, merged_column, type, collation, config_id,
                      inline_column, group_column, order_column)
              .c_str());

  tables::Merged::CreateObjects(db, config_id,
                                {
                                    .Table = target.Table.Name,
                                    .Column = target.Merged.Name,
                                    .Inline = inline_name,
                                    .Group = target.Group.Name,
                                    .Order = target.Order.Name,
                                    .Counter = options.Counter,
                                });

  std::move(transaction).Commit();
}

}  // namespace smolqlite::fxns
