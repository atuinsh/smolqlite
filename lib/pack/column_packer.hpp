#ifndef SMOLQLITE_PACK_COLUMN_PACKER_HPP
#define SMOLQLITE_PACK_COLUMN_PACKER_HPP

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>

#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/config.hpp"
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
  using Time = std::chrono::sys_time<std::chrono::milliseconds>;

  ColumnPacker(sqlextpp::Sqlite3 db, ConfigId configId,
               std::span<const Tier> tiers, sqlextpp::TextEncoding encoding);

  [[nodiscard]] auto IdleCounter(Time now) const
      -> std::optional<sqlextpp::OwnedValue>;

  /// Return the counter the column was packed through. A missing checkpoint
  /// or an interrupted pass leaves the column unsettled.
  [[nodiscard]] auto RunPass(const tables::Merged::Names& names,
                             ChunkCache& cache, Time now,
                             std::chrono::steady_clock::time_point deadline)
      -> std::optional<sqlextpp::OwnedValue>;

 private:
  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
  tables::Checkpoints checkpoints_;
  std::span<const Tier> tiers_;
  sqlextpp::TextEncoding encoding_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_COLUMN_PACKER_HPP
