#ifndef SQLEXTPP_UTILS_HPP
#define SQLEXTPP_UTILS_HPP

#include <algorithm>
#include <functional>
#include <string_view>

namespace sqlextpp {

/// Compares like SQLite's `NOCASE`, which folds ASCII letters only.
[[nodiscard]] constexpr auto EqualsNoCase(std::string_view lhs,
                                          std::string_view rhs) noexcept
    -> bool {
  const auto fold = [](char character) -> char {
    return character >= 'A' && character <= 'Z'
               ? static_cast<char>(character - 'A' + 'a')
               : character;
  };
  return std::ranges::equal(lhs, rhs, {}, fold, fold);
}

}  // namespace sqlextpp

#endif  // SQLEXTPP_UTILS_HPP
