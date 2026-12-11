#include "service.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <ratio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "column.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/packer.hpp"
#include "smolqlite/seen_writes.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/client_data.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/db_config_override_scope.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/transaction.hpp"

namespace smolqlite::fxns {

namespace {

constexpr auto kSettledTables = "smolqlite_settled_tables";

struct SettledTables {
  std::optional<SeenWrites> At;
  std::unordered_map<
      ConfigId, std::vector<std::optional<tables::Checkpoints::Checkpoint>>>
      PackedThrough;
};

[[nodiscard]] auto RestoreObjects(sqlextpp::Sqlite3 db, ConfigId configId,
                                  const tables::Merged::Names& names) -> bool {
  if (tables::Merged::HasObjects(db, configId, names.Table)) {
    return true;
  }

  const std::array<std::reference_wrapper<const sqlextpp::Identifier>, 5> used =
      {names.Column, names.Inline, names.Group, names.Order, names.Counter};
  const auto has_column = [&](const sqlextpp::Identifier& column) -> bool {
    return db.HasColumn(names.Table, column);
  };
  if (!std::ranges::all_of(used, has_column)) {
    return false;
  }

  tables::Merged::CreateObjects(db, configId, names);
  return tables::Merged::HasObjects(db, configId, names.Table);
}

void RecordNames(tables::Config& config, ConfigId configId,
                 MergeColumn::Options options,
                 const tables::Merged::Names& names) {
  options.Group = names.Group;
  options.Order = names.Order;
  options.Counter = names.Counter;
  config.Update({
      .Id = configId,
      .Table = names.Table,
      .Column = names.Column,
      .Inline = names.Inline,
      .Options = options.ToJson(),
  });
}

}  // namespace

void Service::operator()(sqlextpp::Context& ctx,
                         std::uint16_t timeoutMs) const {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};

  auto db = ctx.Db();
  if (const auto writer = db.ActiveWriter()) {
    throw sqlextpp::exception::WriteInProgress{kName, *writer};
  }

  tables::Config config{db};
  if (!config.Exists()) {
    return;
  }

  const auto encoding = db.Encoding();
  const auto now = std::chrono::floor<std::chrono::milliseconds>(
      std::chrono::system_clock::now());

  const sqlextpp::DbConfigOverrideScope triggers{
      db, sqlextpp::db_config::kEnableTrigger, false};
  const ChunkCache::ChunkWriteScope chunk_writes{db};
  sqlextpp::Transaction transaction{db};

  const auto entries = config.All();
  auto& settled =
      db.ClientData().TryEmplace<SettledTables>(kSettledTables).first;
  const bool unchanged = settled.At == SeenWrites::Of(db);
  std::unordered_map<
      ConfigId, std::vector<std::optional<tables::Checkpoints::Checkpoint>>>
      packed_through;
  for (const auto& entry : entries) {
    const auto options = MergeColumn::Options::FromJson(entry.Options);
    const auto& tiers = options.Tiers;
    tables::Checkpoints checkpoints{db, entry.Id};
    const auto idle_checkpoint = [&](const MergeColumn::Options::Tier& tier)
        -> std::optional<tables::Checkpoints::Checkpoint> {
      return checkpoints.NewestAt(now - tier.IdleTime);
    };
    if (const auto packed = settled.PackedThrough.find(entry.Id);
        unchanged && packed != settled.PackedThrough.end() &&
        std::ranges::equal(tiers, packed->second, {}, idle_checkpoint)) {
      packed_through.insert(*packed);
      continue;
    }

    const tables::Merged::Names stored{
        .Table = entry.Table,
        .Column = entry.Column,
        .Inline = entry.Inline,
        .Group = options.Group,
        .Order = options.Order,
        .Counter = options.Counter,
    };
    const auto names = tables::Merged::CurrentNames(db, entry.Id, stored);
    const auto cache = ChunkCache::Of(db, entry.Id);
    if (!cache || !RestoreObjects(db, entry.Id, names)) {
      continue;
    }

    if (names != stored) {
      RecordNames(config, entry.Id, options, names);
    }

    checkpoints.Record(now, names.Table, names.Counter);
    checkpoints.Prune(now - tiers.back().IdleTime);

    const auto idle_checkpoints = tiers |
                                  std::views::transform(idle_checkpoint) |
                                  std::ranges::to<std::vector>();
    const auto& fresh = idle_checkpoints.front();
    if (!fresh) {
      continue;
    }

    const tables::Merged merged{db, entry.Id, names};
    auto& chunk_cache = cache.value();
    const auto packer = [&](std::int64_t index,
                            const MergeColumn::Options::Tier& tier) -> Packer {
      return {
          merged,
          tables::Chunks{db, entry.Id},
          tables::Dead{db, entry.Id},
          chunk_cache,
          {
              .Tier = index,
              .ChunkSizeBytes = tier.ChunkSizeBytes,
              .Level = tier.Level,
              .Deadline = deadline,
              .Encoding = encoding,
          },
      };
    };

    auto pass = packer(0, tiers.front())
                    .PackIdleGroups({
                        .Since = fresh->Time,
                        .Counter = fresh->Counter.View(),
                    });
    for (const auto& [index, tier] : std::views::enumerate(tiers) |
                                         std::views::drop(1) |
                                         std::views::reverse) {
      const auto& idle = idle_checkpoints[index];
      if (idle &&
          packer(index, tier)
                  .PromoteIdleGroups(
                      {.Since = idle->Time, .Counter = idle->Counter.View()}) ==
              Packer::Pass::kOutOfTime) {
        pass = Packer::Pass::kOutOfTime;
      }
    }

    if (pass == Packer::Pass::kFinished) {
      packed_through.emplace(entry.Id, idle_checkpoints);
    }
  }

  std::move(transaction).Commit();
  if (db.IsAutocommit()) {
    settled = {
        .At = SeenWrites::Of(db),
        .PackedThrough = std::move(packed_through),
    };
  }
}

}  // namespace smolqlite::fxns
