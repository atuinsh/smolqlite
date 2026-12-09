#ifndef TPAC_OPAQUE_HPP
#define TPAC_OPAQUE_HPP

#include <array>
#include <cstddef>
#include <utility>

#include "tpac/detail.hpp"

namespace tpac {

template <std::size_t N>
  requires(N > 0)
class Opaque {
 public:
  constexpr explicit Opaque(std::array<std::byte, N> bytes) noexcept
      : bytes_{std::move(bytes)} {}

  [[nodiscard]] constexpr auto Value() const noexcept
      -> const std::array<std::byte, N>& {
    return bytes_;
  }

 private:
  std::array<std::byte, N> bytes_;
};

template <std::size_t N>
inline constexpr bool detail::kIsWire<Opaque<N>> = true;

}  // namespace tpac

#endif  // TPAC_OPAQUE_HPP
