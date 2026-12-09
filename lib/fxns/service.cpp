#include "service.hpp"

#include <chrono>
#include <cstdint>
#include <utility>

#include "../tables/tables.hpp"
#include "column.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/transaction.hpp"

namespace smolqlite::fxns {

void Service::operator()(sqlextpp::Context& ctx,
                         std::uint16_t timeoutMs) const {
  [[maybe_unused]] const auto timeout = std::chrono::milliseconds{timeoutMs};

  const auto db = ctx.Db();
  if (const auto writer = db.ActiveWriter()) {
    throw sqlextpp::exception::WriteInProgress{kName, *writer};
  }

  const tables::Config config{db};
  if (!config.Exists()) {
    return;
  }

  const auto now = std::chrono::system_clock::now();

  sqlextpp::Transaction transaction{db};

  for (const auto& entry : config.All()) {
    const auto options = MergeColumn::Options::FromJson(entry.Options);
    tables::Checkpoints checkpoints{db, entry.Id};
    checkpoints.Record(now, entry.Table, options.Counter);
    checkpoints.Prune(now - options.Tiers.back().IdleTime);
  }

  std::move(transaction).Commit();
}

}  // namespace smolqlite::fxns
