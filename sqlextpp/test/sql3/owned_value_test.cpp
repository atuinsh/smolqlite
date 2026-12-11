#include <catch2/catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <variant>

#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/owned_value.hpp"

TEST_CASE("OwnedValue keeps its own copy of text and blob bytes") {
  std::string text = "abc";
  std::array bytes{std::byte{1}, std::byte{2}};
  const sqlextpp::OwnedValue owned_text{
      sqlextpp::AnyValue{std::string_view{text}}};
  const sqlextpp::OwnedValue owned_blob{
      sqlextpp::AnyValue{std::span<const std::byte>{bytes}}};

  text = "xyz";
  bytes.fill(std::byte{0});

  CHECK(std::get<std::string_view>(owned_text.View()) == "abc");
  CHECK(std::ranges::equal(
      std::get<std::span<const std::byte>>(owned_blob.View()),
      std::array{std::byte{1}, std::byte{2}}));
}
