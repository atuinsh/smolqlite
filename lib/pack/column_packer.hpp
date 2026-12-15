#ifndef SMOLQLITE_PACK_COLUMN_PACKER_HPP
#define SMOLQLITE_PACK_COLUMN_PACKER_HPP

#include <chrono>
#include <cstdint>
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

namespace sqlextpp {
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {
class ChunkCache;
}  // namespace smolqlite

namespace smolqlite::pack {

class ColumnPacker {
 public:
  ColumnPacker(sqlextpp::Sqlite3 db, ConfigId configId,
               std::span<const Tier> tiers, sqlextpp::TextEncoding encoding)
      : db_(db),
        config_id_(configId),
        checkpoints_(db, configId),
        tiers_(tiers),
        encoding_(encoding) {}

  template <typename Duration>
  [[nodiscard]] auto IdleCounter(std::chrono::sys_time<Duration> now) const
      -> std::optional<sqlextpp::OwnedValue> {
    return checkpoints_.CounterAt(
        std::chrono::floor<std::chrono::milliseconds>(now) -
        tiers_.front().IdleTime());
  }

  /// Return the counter the column was packed through. A missing checkpoint
  /// or an interrupted pass leaves the column unsettled.
  template <typename Duration, typename DeadlineDuration>
  [[nodiscard]] auto RunPass(
      const tables::Merged::Names& names, ChunkCache& cache,
      std::chrono::sys_time<Duration> now,
      std::chrono::time_point<std::chrono::steady_clock, DeadlineDuration>
          deadline) -> std::optional<sqlextpp::OwnedValue> {
    const auto checkpoint = std::chrono::floor<std::chrono::milliseconds>(now);
    checkpoints_.Record(checkpoint, names.Table, names.Counter);
    checkpoints_.Prune(checkpoint - tiers_.back().IdleTime());

    auto counter = IdleCounter(checkpoint);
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

 private:
  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
  tables::Checkpoints checkpoints_;
  std::span<const Tier> tiers_;
  sqlextpp::TextEncoding encoding_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_COLUMN_PACKER_HPP
