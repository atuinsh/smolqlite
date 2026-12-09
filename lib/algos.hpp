#ifndef SMOLQLITE_ALGOS_HPP
#define SMOLQLITE_ALGOS_HPP

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <utility>

namespace smolqlite {

template <std::ranges::viewable_range R>
  requires std::ranges::sized_range<R> &&
           std::ranges::random_access_range<const std::views::all_t<R>>
[[nodiscard]] constexpr auto Slices(R&& range, std::size_t size) {
  const std::size_t total = std::ranges::size(range);
  return std::views::iota(0UZ, (total + size - 1) / size) |
         std::views::transform([view = std::views::all(std::forward<R>(range)),
                                total, size](std::size_t index) -> auto {
           const std::size_t offset = index * size;
           return std::views::counted(std::ranges::begin(view) + offset,
                                      std::min(size, total - offset));
         });
}

template <typename... Ts>
// NOLINTNEXTLINE(misc-multiple-inheritance)
struct Overloaded : Ts... {
  using Ts::operator()...;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_ALGOS_HPP
