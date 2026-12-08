#ifndef SQLEXTPP_UTILS_HPP
#define SQLEXTPP_UTILS_HPP

#include <algorithm>
#include <format>
#include <ranges>
#include <string>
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

[[nodiscard]] inline auto QuoteIdentifier(std::string_view name)
    -> std::string {
  return std::format(R"("{}")",
                     name | std::views::split('"') |
                         std::views::join_with(std::string_view{R"("")"}) |
                         std::ranges::to<std::string>());
}

}  // namespace sqlextpp

#endif  // SQLEXTPP_UTILS_HPP
