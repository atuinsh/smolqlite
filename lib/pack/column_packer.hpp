#ifndef SMOLQLITE_PACK_COLUMN_PACKER_HPP
#define SMOLQLITE_PACK_COLUMN_PACKER_HPP

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "column_dictionary.hpp"
#include "column_pass.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/dictionaries.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tables/sweep.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {
class ChunkCache;
}  // namespace smolqlite

namespace smolqlite::pack {

/// Only a prefix of the configured tiers can have reached its idle cutoff.
struct Schedule {
  std::vector<tables::Checkpoints::Checkpoint> Cutoffs;

  [[nodiscard]] friend auto operator==(const Schedule&, const Schedule&)
      -> bool = default;
};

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
  [[nodiscard]] auto ScheduleAt(std::chrono::sys_time<Duration> now) const
      -> Schedule {
    const auto time = std::chrono::floor<std::chrono::milliseconds>(now);
    Schedule schedule;
    const auto schedule_tier = [&](const Tier& tier) -> bool {
      auto cutoff = checkpoints_.NewestAt(time - tier.IdleTime());
      if (!cutoff) {
        return false;
      }
      schedule.Cutoffs.push_back(std::move(*cutoff));
      return true;
    };
    static_cast<void>(std::ranges::all_of(tiers_, schedule_tier));
    return schedule;
  }

  /// An interrupted pass must be retried, even without further writes.
  template <typename Duration, typename DeadlineDuration>
  [[nodiscard]] auto RunPass(
      const tables::Merged::Names& names, ChunkCache& cache,
      std::chrono::sys_time<Duration> now,
      std::chrono::time_point<std::chrono::steady_clock, DeadlineDuration>
          deadline) -> std::optional<Schedule> {
    const auto checkpoint = std::chrono::floor<std::chrono::milliseconds>(now);
    checkpoints_.Clamp(names.Table, names.Counter);
    checkpoints_.Record(checkpoint, names.Table, names.Counter);
    checkpoints_.Prune(checkpoint - tiers_.back().IdleTime());

    auto schedule = ScheduleAt(checkpoint);
    if (schedule.Cutoffs.empty()) {
      // Dead chunks still need a checkpoint for a later pass to reclaim them.
      if (tables::Chunks{db_, config_id_}.Empty()) {
        checkpoints_.ForgetIfEmpty(names.Table);
      }
      return schedule;
    }

    ColumnPass pass{
        .Merged = tables::Merged{db_, config_id_, names},
        .Chunks = tables::Chunks{db_, config_id_},
        .Dead = tables::Dead{db_, config_id_},
        .Sweep = tables::Sweep{db_, config_id_},
        .Dictionary = ColumnDictionary{tables::Dictionaries{db_, config_id_}},
        .Cache = cache,
        .Encoding = encoding_,
        .Deadline =
            std::chrono::ceil<std::chrono::steady_clock::duration>(deadline),
    };
    if (!Pack(pass, schedule)) {
      return std::nullopt;
    }
    // An empty table had nothing to pack or promote, so the old checkpoints
    // only served to reclaim the chunks of its deleted rows.
    checkpoints_.ForgetIfEmpty(names.Table);
    return schedule;
  }

 private:
  [[nodiscard]] auto Pack(ColumnPass& pass, const Schedule& schedule) const
      -> bool;

  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
  tables::Checkpoints checkpoints_;
  std::span<const Tier> tiers_;
  sqlextpp::TextEncoding encoding_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_COLUMN_PACKER_HPP
