#ifndef SMOLQLITE_TIER_HPP
#define SMOLQLITE_TIER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ratio>
#include <stdexcept>

namespace smolqlite {

class Tier {
 public:
  static constexpr std::size_t kMinSizeBytes = 4UZ * 1024;
  static constexpr std::size_t kMaxSizeBytes = 64UZ * 1024 * 1024;
  static constexpr int kMinLevel = 1;
  static constexpr int kMaxLevel = 22;

  enum class Field : std::uint8_t { kIdleTime, kChunkSizeBytes, kLevel };

  struct OutOfRange final : std::out_of_range {
    Field Which;

    OutOfRange(Field field, std::uint64_t value, std::uint64_t min,
               std::uint64_t max)
        : std::out_of_range(std::format("expected between {} and {}, got {}",
                                        min, max, value)),
          Which(field) {}
  };

  // Accept the full input range before converting to signed milliseconds.
  using Milliseconds = std::chrono::duration<std::uint64_t, std::milli>;

  // Chunk sizes and levels have disjoint ranges, so a swap always throws.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  constexpr Tier(Milliseconds idleTime, std::uint64_t chunkSizeBytes,
                 std::uint64_t level) {
    if (idleTime.count() > std::chrono::milliseconds::max().count()) {
      throw OutOfRange{Field::kIdleTime, idleTime.count(), 0,
                       std::chrono::milliseconds::max().count()};
    }
    if (chunkSizeBytes < kMinSizeBytes || chunkSizeBytes > kMaxSizeBytes) {
      throw OutOfRange{Field::kChunkSizeBytes, chunkSizeBytes, kMinSizeBytes,
                       kMaxSizeBytes};
    }
    if (level < kMinLevel || level > kMaxLevel) {
      throw OutOfRange{Field::kLevel, level, kMinLevel, kMaxLevel};
    }

    idle_time_ = std::chrono::milliseconds{idleTime};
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
  std::chrono::milliseconds idle_time_;
  std::size_t chunk_size_bytes_;
  std::int8_t level_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_TIER_HPP
