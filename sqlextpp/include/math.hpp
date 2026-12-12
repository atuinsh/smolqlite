#ifndef SQLEXTHPP_MATH_HPP
#define SQLEXTHPP_MATH_HPP

#include <expected>
#include <type_traits>

namespace sqlextpp {

template <typename... Ts>
struct LargestType;

template <typename T>
struct LargestType<T> {
  using Type = T;
};

template <typename T, typename U, typename... Rest>
struct LargestType<T, U, Rest...> {
  using FirstBigger = std::conditional_t<(sizeof(T) >= sizeof(U)), T, U>;
  using Type = LargestType<FirstBigger, Rest...>::Type;
};

template <typename... Ts>
using LargestTypeT = LargestType<Ts...>::Type;

struct MulOverflowError {};

template <typename T, typename U>
[[nodiscard]] constexpr auto MulOverflow(T op1, U op2) noexcept
    -> std::expected<LargestTypeT<T, U>, MulOverflowError> {
  LargestTypeT<T, U> result{};

  if (__builtin_mul_overflow(op1, op2, &result)) [[unlikely]] {
    return std::unexpected{MulOverflowError{}};
  }

  return result;
}

}  // namespace sqlextpp

#endif  // SQLEXTHPP_MATH_HPP
