#include <catch2/catch_amalgamated.hpp>

#include <string_view>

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
