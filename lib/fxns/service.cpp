#include "service.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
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
  std::unordered_map<ConfigId, sqlextpp::OwnedValue> PackedThrough;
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

  if (db.HasAttachedDbs()) {
    throw sqlextpp::exception::AttachedDb{kName};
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
  std::unordered_map<ConfigId, sqlextpp::OwnedValue> packed_through;
  for (const auto& entry : entries) {
    const auto options = MergeColumn::Options::FromJson(entry.Options);
    const auto& tier = options.Tiers.front();
    tables::Checkpoints checkpoints{db, entry.Id};
    if (const auto packed = settled.PackedThrough.find(entry.Id);
        unchanged && packed != settled.PackedThrough.end() &&
        checkpoints.CounterAt(now - tier.IdleTime) == packed->second) {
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
    checkpoints.Prune(now - options.Tiers.back().IdleTime);

    const auto idle_counter = checkpoints.CounterAt(now - tier.IdleTime);
    if (!idle_counter) {
      continue;
    }

    Packer packer{
        tables::Merged{db, entry.Id, names},
        tables::Chunks{db, entry.Id},
        tables::Dead{db, entry.Id},
        cache.value(),
        {
            .ChunkSizeBytes = tier.ChunkSizeBytes,
            .Level = tier.Level,
            .Deadline = deadline,
            .Encoding = encoding,
        },
    };
    if (packer.PackIdleGroups(idle_counter->View()) ==
        Packer::Pass::kFinished) {
      packed_through.emplace(entry.Id, *idle_counter);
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
