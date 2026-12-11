#include "service.hpp"

#include <chrono>
#include <cstdint>
#include <ranges>
#include <utility>

#include "../packer.hpp"
#include "../tables/tables.hpp"
#include "column.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/db_config_override_scope.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/transaction.hpp"

namespace smolqlite::fxns {

void Service::operator()(sqlextpp::Context& ctx,
                         std::uint16_t timeoutMs) const {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};

  const auto db = ctx.Db();
  if (const auto writer = db.ActiveWriter()) {
    throw sqlextpp::exception::WriteInProgress{kName, *writer};
  }

  const tables::Config config{db};
  if (!config.Exists()) {
    return;
  }

  const auto now = std::chrono::floor<std::chrono::milliseconds>(
      std::chrono::system_clock::now());

  const sqlextpp::DbConfigOverrideScope triggers{
      db, sqlextpp::db_config::kEnableTrigger, false};
  sqlextpp::Transaction transaction{db};

  for (const auto& entry : config.All()) {
    auto inline_column = tables::Merged::InlineColumn(entry.Column);
    if (!db.HasColumn(entry.Table, inline_column)) {
      continue;
    }

    const auto options = MergeColumn::Options::FromJson(entry.Options);
    tables::Checkpoints checkpoints{db, entry.Id};
    checkpoints.Record(now, entry.Table, options.Counter);
    checkpoints.Prune(now - options.Tiers.back().IdleTime);

    const auto& tiers = options.Tiers;
    const auto idle_counter =
        checkpoints.CounterAt(now - tiers.front().IdleTime);
    if (!idle_counter) {
      continue;
    }

    const tables::Merged merged{
        db,
        entry.Id,
        entry.Table,
        {
            .Inline = std::move(inline_column),
            .Group = options.Group,
            .Order = options.Order,
            .Counter = options.Counter,
        },
    };
    const auto packer = [&](std::int64_t index,
                            const MergeColumn::Options::Tier& tier) -> Packer {
      return {
          merged,
          tables::Chunks{db, entry.Id},
          tables::Dead{db, entry.Id},
          {
              .Tier = index,
              .ChunkSizeBytes = tier.ChunkSizeBytes,
              .Level = tier.Level,
              .Deadline = deadline,
          },
      };
    };

    packer(0, tiers.front()).PackIdleGroups(idle_counter->View());
    for (const auto& [index, tier] : std::views::enumerate(tiers) |
                                         std::views::drop(1) |
                                         std::views::reverse) {
      if (const auto counter = checkpoints.CounterAt(now - tier.IdleTime)) {
        packer(index, tier).PromoteIdleGroups(counter->View());
      }
    }
  }

  std::move(transaction).Commit();
}

}  // namespace smolqlite::fxns
