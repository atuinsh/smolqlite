#ifndef TPAC_DETAIL_HPP
#define TPAC_DETAIL_HPP

#include <algorithm>
#include <array>
#include <climits>
#include <concepts>
#include <cstddef>
#include <functional>
#include <span>
#include <type_traits>
#include <utility>

namespace tpac::detail {

template <typename T>
inline constexpr std::size_t kBitsOf = sizeof(T) * CHAR_BIT;

template <typename T, typename... Ts>
inline constexpr std::size_t kCount =
    (std::size_t{std::same_as<T, Ts>} + ... + std::size_t{0});

template <typename T, typename... Ts>
concept OneOf = kCount<T, Ts...> == 1;

template <typename... Ts>
concept Distinct = ((kCount<Ts, Ts...> == 1) && ...);

template <typename T, typename... Ts>
  requires OneOf<T, Ts...>
inline constexpr std::size_t kIndexOf = [] -> std::size_t {
  constexpr std::array<bool, sizeof...(Ts)> kMatches{std::same_as<T, Ts>...};
  return static_cast<std::size_t>(std::ranges::find(kMatches, true) -
                                  kMatches.begin());
}();

template <std::size_t N>
[[nodiscard]] constexpr auto SumBefore(const std::array<std::size_t, N>& values,
                                       std::size_t index) noexcept
    -> std::size_t {
  return std::ranges::fold_left(std::span{values}.first(index), std::size_t{0},
                                std::plus{});
}

template <typename T>
inline constexpr bool kIsWire = false;

template <typename T>
struct ValueOfImpl {
  using Type = T;
};

template <typename T>
  requires requires(const T& wire) { wire.Value(); }
struct ValueOfImpl<T> {
  using Type = std::remove_cvref_t<decltype(std::declval<const T&>().Value())>;
};

template <typename T>
using ValueOf = ValueOfImpl<T>::Type;

template <typename T>
concept Wire = kIsWire<T>;

}  // namespace tpac::detail

#endif  // TPAC_DETAIL_HPP
