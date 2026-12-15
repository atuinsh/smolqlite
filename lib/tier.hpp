#ifndef SMOLQLITE_TIER_HPP
#define SMOLQLITE_TIER_HPP

#include <chrono>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ratio>
#include <stdexcept>
#include <utility>

namespace smolqlite {

/// Zero-based position in a column's configured tiers.
struct TierId {
  std::int64_t Value;

  [[nodiscard]] friend constexpr auto operator<=>(TierId,
                                                  TierId) noexcept = default;
};

class Tier {
 public:
  static constexpr std::size_t kMinSizeBytes = 4UZ * 1024;
  static constexpr std::size_t kMaxSizeBytes = 64UZ * 1024 * 1024;
  static constexpr int kMinLevel = 1;
  static constexpr int kMaxLevel = 22;

  enum class Field : std::uint8_t { kIdleTime, kChunkSizeBytes, kLevel };

  struct OutOfRange final : std::out_of_range {
    Field Which;

    template <typename Rep>
    OutOfRange(Field field, Rep value, std::uint64_t min, std::uint64_t max)
        : std::out_of_range(std::format("expected between {} and {}, got {}",
                                        min, max, value)),
          Which(field) {}
  };

  // Chunk sizes and levels have disjoint ranges, so a swap always throws.
  template <typename Rep, typename Period>
  constexpr Tier(std::chrono::duration<Rep, Period> idleTime,
                 // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
                 std::uint64_t chunkSizeBytes, std::uint64_t level)
      : idle_time_(CheckedIdleTime(idleTime)) {
    if (chunkSizeBytes < kMinSizeBytes || chunkSizeBytes > kMaxSizeBytes) {
      throw OutOfRange{Field::kChunkSizeBytes, chunkSizeBytes, kMinSizeBytes,
                       kMaxSizeBytes};
    }
    if (level < kMinLevel || level > kMaxLevel) {
      throw OutOfRange{Field::kLevel, level, kMinLevel, kMaxLevel};
    }

    chunk_size_bytes_ = static_cast<std::size_t>(chunkSizeBytes);
    level_ = static_cast<std::int8_t>(level);
  }

  /// Minimum idle time since the group's newest row.
  [[nodiscard]] constexpr auto IdleTime() const noexcept
      -> std::chrono::milliseconds {
    return idle_time_;
  }

  [[nodiscard]] constexpr auto ChunkSizeBytes() const noexcept -> std::size_t {
    return chunk_size_bytes_;
  }

  [[nodiscard]] constexpr auto Level() const noexcept -> std::int8_t {
    return level_;
  }

  [[nodiscard]] friend constexpr auto operator==(const Tier&, const Tier&)
      -> bool = default;

 private:
  template <typename Rep, typename Period>
  [[nodiscard]] static constexpr auto CheckedIdleTime(
      std::chrono::duration<Rep, Period> idleTime)
      -> std::chrono::milliseconds {
    constexpr auto kMax = std::chrono::milliseconds::max().count();
    constexpr auto kScale = std::ratio_divide<Period, std::milli>{};
    if constexpr (std::integral<Rep> && kScale.den == 1) {
      // Check in the caller's units before multiplying by milliseconds per tick.
      constexpr auto kLimit = kMax / kScale.num;
      if (idleTime.count() < 0 || std::cmp_greater(idleTime.count(), kLimit)) {
        throw OutOfRange{Field::kIdleTime, idleTime.count(), 0, kLimit};
      }
      return std::chrono::milliseconds{idleTime};
    } else {
      // Round up so packing never starts before the requested minimum.
      const std::chrono::duration<double, std::milli> millis = idleTime;
      if (millis.count() >= 0 && millis.count() < static_cast<double>(kMax)) {
        if constexpr (kScale.num == 1 && std::integral<Rep>) {
          return std::chrono::ceil<std::chrono::milliseconds>(idleTime);
        }
        return std::chrono::ceil<std::chrono::milliseconds>(millis);
      }
      throw OutOfRange{Field::kIdleTime, millis.count(), 0, kMax};
    }
  }

  std::chrono::milliseconds idle_time_;
  std::size_t chunk_size_bytes_;
  std::int8_t level_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_TIER_HPP
