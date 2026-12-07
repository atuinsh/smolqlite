#ifndef SQLEXTPP_SQL3_TYPES_HPP
#define SQLEXTPP_SQL3_TYPES_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

namespace sqlextpp {

namespace detail {

template <typename T>
inline constexpr bool kIsOptional = false;

template <typename T>
inline constexpr bool kIsOptional<std::optional<T>> = true;

template <typename T, typename... Us>
concept OneOf = std::disjunction_v<std::is_same<T, Us>...>;

template <typename T>
concept Integer = std::integral<T> &&
                  !OneOf<T, bool, char, wchar_t, char8_t, char16_t, char32_t>;

}  // namespace detail

template <typename T>
concept SqlValue = detail::OneOf<T, std::int64_t, double, std::string_view,
                                 std::span<const std::byte>>;

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_TYPES_HPP
