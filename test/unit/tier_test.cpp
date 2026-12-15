#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstdint>
#include <ratio>

#include "smolqlite/tier.hpp"

using smolqlite::Tier;

TEST_CASE("Tier checks bounds before narrowing its inputs") {
  constexpr auto kIdle = std::chrono::milliseconds::zero();
  CHECK_THROWS_AS(
      (Tier{std::chrono::duration<std::uint64_t, std::milli>::max(), 4096, 1}),
      Tier::OutOfRange);
  CHECK_THROWS_AS((Tier{kIdle, 4095, 1}), Tier::OutOfRange);
  CHECK_THROWS_AS((Tier{kIdle, 67108865, 1}), Tier::OutOfRange);
  CHECK_THROWS_AS((Tier{kIdle, 4096, 0}), Tier::OutOfRange);
  CHECK_THROWS_AS((Tier{kIdle, 4096, 257}), Tier::OutOfRange);
}
