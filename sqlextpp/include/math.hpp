#ifndef SQLEXTHPP_MATH_HPP
#define SQLEXTHPP_MATH_HPP

#include <concepts>
#include <expected>
#include <type_traits>

#if defined(_MSC_VER) && !defined(__clang__)
#include <limits>
#endif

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

template <std::unsigned_integral T, std::unsigned_integral U>
[[nodiscard]] constexpr auto MulOverflow(T op1, U op2) noexcept
    -> std::expected<LargestTypeT<T, U>, MulOverflowError> {
  using Result = LargestTypeT<T, U>;

#if defined(_MSC_VER) && !defined(__clang__)
  if (op1 != 0 && op2 > std::numeric_limits<Result>::max() / op1) [[unlikely]] {
    return std::unexpected{MulOverflowError{}};
  }

  return static_cast<Result>(op1 * op2);
#else
  Result result{};
  if (__builtin_mul_overflow(op1, op2, &result)) [[unlikely]] {
    return std::unexpected{MulOverflowError{}};
  }

  return result;
#endif
}

}  // namespace sqlextpp

#endif  // SQLEXTHPP_MATH_HPP
