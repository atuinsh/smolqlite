#ifndef SMOLQLITE_BENCH_TIERS_TIERS_HPP
#define SMOLQLITE_BENCH_TIERS_TIERS_HPP

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

namespace smolqlite::bench {

inline constexpr std::size_t kBytesPerKib = 1024;

constexpr auto Tier(std::size_t chunkSizeKib, std::uint8_t level)
    -> sqlutils::Db::Tier {
  return {std::chrono::milliseconds::zero(), chunkSizeKib * kBytesPerKib,
          level};
}

inline constexpr std::array kTiers = {
    Tier(16, 3),
    Tier(64, 3),
    Tier(256, 3),
    Tier(256, 19),
};

inline constexpr sqlutils::Db::Tier kDefaultTier = Tier(256, 3);

}  // namespace smolqlite::bench

#endif
