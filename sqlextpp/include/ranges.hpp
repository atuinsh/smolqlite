#ifndef SQLEXTPP_RANGES_HPP
#define SQLEXTPP_RANGES_HPP

#include <algorithm>
#include <cstddef>
#include <functional>
#include <ranges>
#include <utility>
#include <vector>

namespace sqlextpp {

template <std::ranges::input_range R, typename T, typename Proj = std::identity>
[[nodiscard]] constexpr auto Contains(const R& range, const T& value,
                                      Proj proj = {}) -> bool {
  return std::ranges::find(range, value, std::move(proj)) !=
         std::ranges::end(range);
}

struct ToVector {
  template <std::ranges::input_range R>
  [[nodiscard]] friend constexpr auto operator|(R&& range, ToVector /*to*/)
      -> std::vector<std::ranges::range_value_t<R>> {
    std::vector<std::ranges::range_value_t<R>> values;
    if constexpr (std::ranges::sized_range<R>) {
      values.reserve(static_cast<std::size_t>(std::ranges::size(range)));
    }

    for (auto&& value : std::forward<R>(range)) {
      values.push_back(std::forward<decltype(value)>(value));
    }

    return values;
  }
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_RANGES_HPP
