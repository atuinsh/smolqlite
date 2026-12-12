#include <catch2/catch_amalgamated.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>

#include "sqlextpp/math.hpp"

TEST_CASE("MulOverflow multiplies in the wider operand's type") {
  STATIC_REQUIRE(std::same_as<decltype(sqlextpp::MulOverflow(
                                  std::int8_t{}, std::int16_t{}))::value_type,
                              std::int16_t>);
  STATIC_REQUIRE(sqlextpp::MulOverflow(std::int8_t{100}, std::int16_t{2}) ==
                 200);
  STATIC_REQUIRE(sqlextpp::MulOverflow(std::int32_t{-2}, std::int32_t{3}) ==
                 -6);
}

TEST_CASE("MulOverflow reports a product that does not fit") {
  constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
  STATIC_REQUIRE(sqlextpp::MulOverflow(kMax, std::size_t{1}) == kMax);
  STATIC_REQUIRE_FALSE(sqlextpp::MulOverflow(kMax, std::size_t{2}).has_value());
  STATIC_REQUIRE_FALSE(
      sqlextpp::MulOverflow(std::int8_t{100}, std::int8_t{2}).has_value());
}
