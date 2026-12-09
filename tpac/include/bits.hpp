#ifndef TPAC_BITS_HPP
#define TPAC_BITS_HPP

#include <array>
#include <concepts>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "tpac/detail.hpp"

namespace tpac {

namespace detail {

template <typename T>
concept FieldValue =
    std::unsigned_integral<T> ||
    (std::is_enum_v<T> && std::unsigned_integral<std::underlying_type_t<T>>);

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

  template <typename F>
  static constexpr Raw kMask =
      std::numeric_limits<Raw>::max() >> (detail::kBitsOf<Raw> - F::kWidth);

 public:
  constexpr explicit Bits(Fields::ValueType... values)
      : word_{static_cast<Raw>((Place<Fields>(values) | ...))} {
    static_assert(sizeof(Bits) == sizeof(Word));
  }

  template <typename F>
    requires detail::OneOf<F, Fields...>
  [[nodiscard]] constexpr auto Get() const noexcept -> F::ValueType {
    static_assert(sizeof(Bits) == sizeof(Word));

    return static_cast<F::ValueType>((word_.Value() >> kShift<F>)&kMask<F>);
  }

 private:
  template <typename F>
  [[nodiscard]] static constexpr auto Place(F::ValueType value) -> Raw {
    const auto number = [value] -> auto {
      if constexpr (std::is_enum_v<typename F::ValueType>) {
        return std::to_underlying(value);
      } else {
        return value;
      }
    }();

    if (std::cmp_greater(number, kMask<F>)) {
      throw std::out_of_range{"tpac: value does not fit in its field"};
    }

    return static_cast<Raw>(static_cast<Raw>(number) << kShift<F>);
  }

  Word word_;
};

template <typename Word, typename... Fields>
inline constexpr bool detail::kIsWire<Bits<Word, Fields...>> = true;

}  // namespace tpac

#endif  // TPAC_BITS_HPP
