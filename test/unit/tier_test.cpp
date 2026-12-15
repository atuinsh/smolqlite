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

TEST_CASE(
    "Tier accepts different durations and preserves the minimum idle time") {
  constexpr Tier kDays{std::chrono::days{1}, 4096, 1};
  constexpr Tier kMicros{std::chrono::microseconds{1001}, 4096, 1};
  constexpr Tier kFraction{std::chrono::duration<double>{1.5}, 4096, 1};
  CHECK(kDays.IdleTime() == std::chrono::hours{24});
  CHECK(kMicros.IdleTime() == std::chrono::milliseconds{2});
  CHECK(kFraction.IdleTime() == std::chrono::milliseconds{1500});
  CHECK_THROWS_AS((Tier{std::chrono::microseconds{-1}, 4096, 1}),
                  Tier::OutOfRange);
  CHECK_THROWS_AS((Tier{std::chrono::seconds::max(), 4096, 1}),
                  Tier::OutOfRange);
}

TEST_CASE(
    "Tier rounds fractional milliseconds up without changing exact ones") {
  const auto micros = GENERATE(1, 999, 1000, 1001);
  const std::chrono::microseconds input{micros};
  const std::chrono::duration<double, std::milli> fractional = input;
  const Tier expected{std::chrono::milliseconds{micros > 1000 ? 2 : 1}, 4096,
                      1};
  CHECK((Tier{input, 4096, 1}) == expected);
  CHECK((Tier{fractional, 4096, 1}) == expected);
}

TEST_CASE("Tier rejects negative and overflowing idle times") {
  CHECK_THROWS_AS((Tier{std::chrono::milliseconds{-1}, 4096, 1}),
                  Tier::OutOfRange);
  CHECK_THROWS_AS((Tier{std::chrono::duration<double>::max(), 4096, 1}),
                  Tier::OutOfRange);
}

TEST_CASE("Tier equality accounts for every setting") {
  const Tier tier{std::chrono::seconds{1}, 4096, 1};
  CHECK(tier != (Tier{std::chrono::seconds{2}, 4096, 1}));
  CHECK(tier != (Tier{std::chrono::seconds{1}, 8192, 1}));
  CHECK(tier != (Tier{std::chrono::seconds{1}, 4096, 2}));
}
