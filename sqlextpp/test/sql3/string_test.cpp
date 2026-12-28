#include <fmt/format.h>
#include <catch2/catch_amalgamated.hpp>

#include <algorithm>
#include <compare>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>

#include "sqlextpp/sql3/memory.hpp"
#include "sqlextpp/sql3/string.hpp"

TEST_CASE("String holds its bytes, NUL-terminated") {
  const auto text =
      GENERATE(as<std::string_view>{}, "", "a", std::string_view{"a\0b", 3});
  const sqlextpp::String string{text};
  CHECK(string.view() == text);
  CHECK(string.c_str()[string.size()] == '\0');
}

TEST_CASE("String::Format writes the formatted text") {
  CHECK(sqlextpp::String::Format("{}:{}", 1, "a").view() == "1:a");
}

TEST_CASE("String::release hands over a buffer sqlite can free") {
  const auto text = GENERATE(as<std::string_view>{}, "", "abc");
  sqlextpp::String string{text};
  const sqlextpp::sql3::UniquePtr<char> released{string.release()};
  REQUIRE(released != nullptr);
  CHECK(std::string_view{released.get()} == text);
  CHECK(string.empty());
}

TEST_CASE("String::release on a default-constructed String still allocates") {
  sqlextpp::String string;
  const sqlextpp::sql3::UniquePtr<char> released{string.release()};
  REQUIRE(released != nullptr);
  CHECK(*released == '\0');
}

TEST_CASE("a default-constructed String reads as an empty C string") {
  const sqlextpp::String string;
  REQUIRE(string.c_str() != nullptr);
  CHECK(*string.c_str() == '\0');
}

TEST_CASE("a copied String owns its own copy of the bytes") {
  const sqlextpp::String original{"abc"};
  // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
  const sqlextpp::String constructed{original};
  sqlextpp::String assigned;
  assigned = original;

  CHECK(constructed == original);
  CHECK(constructed.data() != original.data());
  CHECK(assigned == original);
  CHECK(assigned.data() != original.data());
}

TEST_CASE("String compares by its bytes, NUL included") {
  const auto [lhs, rhs, order] =
      GENERATE(table<std::string_view, std::string_view, std::strong_ordering>({
          {"a", "a", std::strong_ordering::equal},
          {"a", "b", std::strong_ordering::less},
          {"b", "a", std::strong_ordering::greater},
          {"a", std::string_view{"a\0", 2}, std::strong_ordering::less},
          {std::string_view{"a\0b", 3}, std::string_view{"a\0a", 3},
           std::strong_ordering::greater},
      }));
  const sqlextpp::String string{lhs};
  CHECK((string <=> sqlextpp::String{rhs}) == order);
  CHECK((string <=> rhs) == order);
  CHECK((string == sqlextpp::String{rhs}) == std::is_eq(order));
  CHECK((string == rhs) == std::is_eq(order));
}

TEST_CASE("EncodedText holds its pieces back to back, in its encoding") {
  const auto [head, tail, joined] =
      GENERATE(table<std::string_view, std::string_view, std::string_view>({
          {"", "", ""},
          {"\xFF\xFE", "", "\xFF\xFE"},
          {"", "A", "A"},
          {"\xFF\xFE", std::string_view{"A\0", 2},
           std::string_view{"\xFF\xFE"
                            "A\0",
                            4}},
      }));
  const sqlextpp::EncodedText text{
      sqlextpp::TextEncoding::kUtf16le,
      {std::as_bytes(std::span{head}), std::as_bytes(std::span{tail})}};
  CHECK(
      std::ranges::equal(text.view().Bytes, std::as_bytes(std::span{joined})));
  CHECK(text.view().Encoding == sqlextpp::TextEncoding::kUtf16le);
}

TEST_CASE("EncodedText::release hands over a buffer sqlite can free") {
  const auto bytes =
      GENERATE(as<std::string_view>{}, "", std::string_view{"A\0", 2});
  sqlextpp::EncodedText text{sqlextpp::TextEncoding::kUtf16le,
                             {std::as_bytes(std::span{bytes})}};
  const sqlextpp::sql3::UniquePtr<char> released{text.release()};
  REQUIRE(released != nullptr);
  CHECK(std::string_view{released.get(), bytes.size()} == bytes);
  CHECK(text.view().Bytes.empty());
}
