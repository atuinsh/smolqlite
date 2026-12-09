#ifndef TPAC_ENDIAN_HPP
#define TPAC_ENDIAN_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <concepts>
#include <cstddef>
#include <span>
#include <stdexcept>

#include "tpac/detail.hpp"

namespace tpac {

static_assert(std::endian::native == std::endian::little ||
              std::endian::native == std::endian::big);

template <std::integral T, std::endian Order, std::size_t Bytes = sizeof(T)>
  requires(Bytes > 0 && Bytes <= sizeof(T) &&
           (Bytes == sizeof(T) || std::unsigned_integral<T>))
class Endian {
 public:
  constexpr explicit Endian(T value) noexcept(Bytes == sizeof(T)) {
    static_assert(sizeof(Endian) == Bytes);

    if constexpr (Bytes < sizeof(T)) {
      if (value >> (Bytes * CHAR_BIT) != 0) {
        throw std::out_of_range{"tpac: value does not fit in its bytes"};
      }
    }

    const auto wide =
        std::bit_cast<std::array<std::byte, sizeof(T)>>(Reorder(value));
    std::ranges::copy(LowBytes(wide), bytes_.begin());
  }

  [[nodiscard]] constexpr auto Value() const noexcept -> T {
    static_assert(sizeof(Endian) == Bytes);

    std::array<std::byte, sizeof(T)> wide{};
    std::ranges::copy(bytes_, LowBytes(wide).begin());
    return Reorder(std::bit_cast<T>(wide));
  }

 private:
  [[nodiscard]] static constexpr auto LowBytes(auto& wide) noexcept {
    if constexpr (Order == std::endian::little) {
      return std::span{wide}.template first<Bytes>();
    } else {
      return std::span{wide}.template last<Bytes>();
    }
  }

  [[nodiscard]] static constexpr auto Reorder(T value) noexcept -> T {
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
