#include <catch2/catch_amalgamated.hpp>

#include <string_view>
#include <tuple>

#include "sqlextpp/utils.hpp"

TEST_CASE("EqualsNoCase folds ASCII letters and nothing else") {
  const auto [lhs, rhs, equal] =
      GENERATE(table<std::string_view, std::string_view, bool>({
          {"abc", "ABC", true},
          {"Az_09", "aZ_09", true},
          {"@", "`", false},
          {"[", "{", false},
          {"É", "é", false},
          {"a", "ab", false},
      }));
  CHECK(sqlextpp::EqualsNoCase(lhs, rhs) == equal);
}
