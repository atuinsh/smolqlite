#ifndef SMOLQLITE_TIER_HPP
#define SMOLQLITE_TIER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace smolqlite {

struct Tier {
  static constexpr std::size_t kMinSizeBytes = 4UZ * 1024;
  static constexpr std::size_t kMaxSizeBytes = 64UZ * 1024 * 1024;
  static constexpr int kMinLevel = 1;
  static constexpr int kMaxLevel = 22;

  /// Minimum idle time since the group's newest row.
  std::chrono::milliseconds IdleTime;
  std::size_t ChunkSizeBytes; /*!< The target size of the merged chunk. */
  std::int8_t Level;          /*!< Compression level. */

  [[nodiscard]] friend constexpr auto operator==(const Tier&, const Tier&)
      -> bool = default;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_TIER_HPP
