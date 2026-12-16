#include <catch2/catch_amalgamated.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>

#include "sqlextpp/math.hpp"

TEST_CASE("MulOverflow multiplies in the wider operand's type") {
  STATIC_REQUIRE(std::same_as<decltype(sqlextpp::MulOverflow(
                                  std::uint8_t{}, std::uint16_t{}))::value_type,
                              std::uint16_t>);
  STATIC_REQUIRE(sqlextpp::MulOverflow(std::uint8_t{200}, std::uint16_t{2}) ==
                 400);
}

TEST_CASE("MulOverflow accepts a zero operand") {
  constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
  CHECK(sqlextpp::MulOverflow(std::size_t{0}, kMax) == 0);
  CHECK(sqlextpp::MulOverflow(kMax, std::size_t{0}) == 0);
}

TEST_CASE("MulOverflow reports a product that does not fit") {
  constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
  STATIC_REQUIRE(sqlextpp::MulOverflow(kMax, std::size_t{1}) == kMax);
  STATIC_REQUIRE_FALSE(sqlextpp::MulOverflow(kMax, std::size_t{2}).has_value());
  STATIC_REQUIRE_FALSE(
      sqlextpp::MulOverflow(std::uint8_t{200}, std::uint8_t{2}).has_value());
}
