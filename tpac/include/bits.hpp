#ifndef TPAC_BITS_HPP
#define TPAC_BITS_HPP

#include <array>
#include <concepts>
#include <cstddef>
#include <limits>
#include <type_traits>
#include <utility>

#include "tpac/detail.hpp"

namespace tpac {

namespace detail {

template <typename T>
concept FieldValue = std::unsigned_integral<T> || std::is_enum_v<T>;

}  // namespace detail

template <detail::FieldValue T, std::size_t Width>
  requires(Width > 0 && Width <= detail::kBitsOf<T>)
struct Field {
  using ValueType = T;
  static constexpr std::size_t kWidth = Width;
};

template <detail::Wire Word, typename... Fields>
  requires detail::Distinct<Fields...>
class Bits {
  using Raw = decltype(std::declval<const Word&>().Value());

  static_assert(std::unsigned_integral<Raw>);
  static_assert((Fields::kWidth + ...) == detail::kBitsOf<Raw>);

  template <typename F>
  static constexpr std::size_t kShift = detail::SumBefore(
      std::array{Fields::kWidth...}, detail::kIndexOf<F, Fields...>);

 public:
  template <typename F>
    requires detail::OneOf<F, Fields...>
  [[nodiscard]] constexpr auto Get() const noexcept -> F::ValueType {
    static_assert(sizeof(Bits) == sizeof(Word));

    constexpr Raw kMask =
        std::numeric_limits<Raw>::max() >> (detail::kBitsOf<Raw> - F::kWidth);
    return static_cast<F::ValueType>((word_.Value() >> kShift<F>)&kMask);
  }

 private:
  Word word_;
};

template <typename Word, typename... Fields>
inline constexpr bool detail::kIsWire<Bits<Word, Fields...>> = true;

}  // namespace tpac

#endif  // TPAC_BITS_HPP
