#include "column_packer.hpp"

#include <chrono>
#include <optional>
#include <ratio>
#include <span>

#include "inline_packer.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::pack {

ColumnPacker::ColumnPacker(sqlextpp::Sqlite3 db, ConfigId configId,
                           std::span<const Tier> tiers,
                           sqlextpp::TextEncoding encoding)
    : db_(db),
      config_id_(configId),
      checkpoints_(db, configId),
      tiers_(tiers),
      encoding_(encoding) {}

auto ColumnPacker::IdleCounter(
    std::chrono::sys_time<std::chrono::milliseconds> now) const
    -> std::optional<sqlextpp::OwnedValue> {
  return checkpoints_.CounterAt(now - tiers_.front().IdleTime());
}

auto ColumnPacker::RunPass(const tables::Merged::Names& names,
                           ChunkCache& cache,
                           std::chrono::sys_time<std::chrono::milliseconds> now,
                           std::chrono::steady_clock::time_point deadline)
    -> std::optional<sqlextpp::OwnedValue> {
  checkpoints_.Record(now, names.Table, names.Counter);
  checkpoints_.Prune(now - tiers_.back().IdleTime());

  auto counter = IdleCounter(now);
  if (!counter) {
    return std::nullopt;
  }

  InlinePacker packer{
      tables::Merged{db_, config_id_, names},
      tables::Chunks{db_, config_id_},
      tables::Dead{db_, config_id_},
      cache,
      tiers_.front(),
      encoding_,
      deadline,
  };
  if (packer.PackIdleGroups(counter->View()) ==
      InlinePacker::Pass::kOutOfTime) {
    return std::nullopt;
  }
  return counter;
}

}  // namespace smolqlite::pack
