#include "service.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <ratio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "column.hpp"
#include "smolqlite/packer.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tables/merged.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/db_config_override_scope.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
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

  const auto encoding = db.Encoding();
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

    const auto& tier = options.Tiers.front();
    const auto idle_counter = checkpoints.CounterAt(now - tier.IdleTime);
    if (!idle_counter) {
      continue;
    }

    Packer packer{
        tables::Merged{
            db,
            entry.Id,
            entry.Table,
            {
                .Inline = std::move(inline_column),
                .Group = options.Group,
                .Order = options.Order,
                .Counter = options.Counter,
            },
        },
        tables::Chunks{db, entry.Id},
        {
            .ChunkSizeBytes = tier.ChunkSizeBytes,
            .Level = tier.Level,
            .Deadline = deadline,
            .Encoding = encoding,
        },
    };
    packer.PackIdleGroups(idle_counter->View());
  }

  std::move(transaction).Commit();
}

}  // namespace smolqlite::fxns
