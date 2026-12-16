#ifndef TPAC_ENDIAN_HPP
#define TPAC_ENDIAN_HPP

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>

#include "tpac/detail.hpp"

namespace tpac {

static_assert(std::endian::native == std::endian::little ||
              std::endian::native == std::endian::big);

template <std::integral T, std::endian Order>
class Endian {
 public:
  constexpr explicit Endian(T value) noexcept
      : bytes_{std::bit_cast<decltype(bytes_)>(Reorder(value))} {}

  [[nodiscard]] constexpr auto Value() const noexcept -> T {
    return Reorder(std::bit_cast<T>(bytes_));
  }

 private:
  [[nodiscard]] static constexpr auto Reorder(T value) noexcept -> T {
    if constexpr (Order == std::endian::native) {
      return value;
    } else {
      return std::byteswap(value);
    }
  }

  std::array<std::byte, sizeof(T)> bytes_;
};

namespace detail {

template <std::integral T, std::endian Order>
inline constexpr bool kIsWire<Endian<T, Order>> = true;

}  // namespace detail

template <std::integral T>
using LE = Endian<T, std::endian::little>;

template <std::integral T>
using BE = Endian<T, std::endian::big>;

template <std::integral T>
using NE = Endian<T, std::endian::native>;

}  // namespace tpac

#endif  // TPAC_ENDIAN_HPP
