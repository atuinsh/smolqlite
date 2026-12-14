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
  std::unordered_map<std::int64_t, sqlextpp::OwnedValue> PackedThrough;
};

[[nodiscard]] auto RestoreObjects(sqlextpp::Sqlite3 db,
                                  const tables::Config::Entry& entry,
                                  const tables::Merged::Columns& columns)
    -> bool {
  const std::array<std::reference_wrapper<const sqlextpp::Identifier>, 4> used =
      {entry.Column, columns.Group, columns.Order, columns.Counter};
  const auto has_column = [&](const sqlextpp::Identifier& column) -> bool {
    return db.HasColumn(entry.Table, column);
  };
  if (!std::ranges::all_of(used, has_column)) {
    return false;
  }

  if (tables::Merged::HasObjects(db, entry.Id, entry.Table)) {
    return true;
  }

  tables::Merged::CreateObjects(db, entry.Id, entry.Table, entry.Column,
                                columns);
  return tables::Merged::HasObjects(db, entry.Id, entry.Table);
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

  const tables::Config config{db};
  if (!config.Exists()) {
    return;
  }

  const auto encoding = db.Encoding();
  const auto now = std::chrono::floor<std::chrono::milliseconds>(
      std::chrono::system_clock::now());

  const sqlextpp::DbConfigOverrideScope triggers{
      db, sqlextpp::db_config::kEnableTrigger, false};
  sqlextpp::Transaction transaction{db};

  const auto entries = config.All();
  auto& settled =
      db.ClientData().TryEmplace<SettledTables>(kSettledTables).first;
  const bool unchanged = settled.At == SeenWrites::Of(db);
  std::unordered_map<std::int64_t, sqlextpp::OwnedValue> packed_through;
  for (const auto& entry : entries) {
    auto inline_column = tables::Merged::InlineColumn(entry.Column);
    if (!db.HasColumn(entry.Table, inline_column)) {
      continue;
    }

    const auto cache = ChunkCache::Of(db, entry.Id);
    if (!cache) {
      continue;
    }

    const auto options = MergeColumn::Options::FromJson(entry.Options);
    const auto& tier = options.Tiers.front();
    tables::Checkpoints checkpoints{db, entry.Id};
    if (const auto packed = settled.PackedThrough.find(entry.Id);
        unchanged && packed != settled.PackedThrough.end() &&
        checkpoints.CounterAt(now - tier.IdleTime) == packed->second) {
      packed_through.insert(*packed);
      continue;
    }

    const tables::Merged::Columns columns{
        .Inline = std::move(inline_column),
        .Group = options.Group,
        .Order = options.Order,
        .Counter = options.Counter,
    };
    if (!RestoreObjects(db, entry, columns)) {
      continue;
    }

    checkpoints.Record(now, entry.Table, options.Counter);
    checkpoints.Prune(now - options.Tiers.back().IdleTime);

    const auto idle_counter = checkpoints.CounterAt(now - tier.IdleTime);
    if (!idle_counter) {
      continue;
    }

    Packer packer{
        tables::Merged{db, entry.Id, entry.Table, columns},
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
