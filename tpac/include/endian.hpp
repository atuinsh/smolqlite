#ifndef TPAC_ENDIAN_HPP
#define TPAC_ENDIAN_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <span>

#include "tpac/detail.hpp"

namespace tpac {

static_assert(std::endian::native == std::endian::little ||
              std::endian::native == std::endian::big);

template <std::integral T, std::endian Order, std::size_t Bytes = sizeof(T)>
  requires(Bytes > 0 && Bytes <= sizeof(T) &&
           (Bytes == sizeof(T) || std::unsigned_integral<T>))
class Endian {
 public:
  [[nodiscard]] constexpr auto Value() const noexcept -> T {
    static_assert(sizeof(Endian) == Bytes);

    std::array<std::byte, sizeof(T)> wide{};
    const std::span<std::byte, Bytes> low =
        Order == std::endian::little ? std::span{wide}.template first<Bytes>()
                                     : std::span{wide}.template last<Bytes>();
    std::ranges::copy(bytes_, low.begin());
    return FromOrder(std::bit_cast<T>(wide));
  }

 private:
  [[nodiscard]] static constexpr auto FromOrder(T value) noexcept -> T {
    if constexpr (Order == std::endian::native) {
      return value;
    } else {
      return std::byteswap(value);
    }
  }

  std::array<std::byte, Bytes> bytes_;
};

template <std::integral T, std::endian Order, std::size_t Bytes>
inline constexpr bool detail::kIsWire<Endian<T, Order, Bytes>> = true;

template <std::integral T, std::size_t Bytes = sizeof(T)>
using LE = Endian<T, std::endian::little, Bytes>;

template <std::integral T, std::size_t Bytes = sizeof(T)>
using BE = Endian<T, std::endian::big, Bytes>;

template <std::integral T, std::size_t Bytes = sizeof(T)>
using NE = Endian<T, std::endian::native, Bytes>;

}  // namespace tpac

#endif  // TPAC_ENDIAN_HPP
