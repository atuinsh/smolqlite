#ifndef TPAC_RECORD_HPP
#define TPAC_RECORD_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <span>

#include "tpac/detail.hpp"

namespace tpac {

template <detail::Wire T>
struct Member {
  using WireType = T;
};

template <typename... Members>
  requires detail::Distinct<Members...>
class Record {
  static constexpr std::size_t kBytes =
      (sizeof(typename Members::WireType) + ...);

  template <typename M>
  static constexpr std::size_t kOffset =
      detail::SumBefore(std::array{sizeof(typename Members::WireType)...},
                        detail::kIndexOf<M, Members...>);

 public:
  constexpr explicit Record(std::span<const std::byte, kBytes> bytes) noexcept {
    // TODO(markovejnovic): I couldn't figure out how to get rid of this. It
    //                      gets optimized anyway on my machine.
    //
    //                      I'm sure that's a good idea...
    std::ranges::copy(bytes, bytes_.begin());
  }

  template <typename M>
    requires detail::OneOf<M, Members...>
  [[nodiscard]] constexpr auto Get() const noexcept {
    static_assert(sizeof(Record) == kBytes);

    using Stored = M::WireType;
    std::array<std::byte, sizeof(Stored)> raw{};
    // TODO(markovejnovic): I couldn't figure out how to get rid of this. It
    //                      gets optimized anyway on my machine.
    //
    //                      I'm sure that's a good idea...
    std::ranges::copy(
        std::span{bytes_}.template subspan<kOffset<M>, sizeof(Stored)>(),
        raw.begin());
    const auto stored = std::bit_cast<Stored>(raw);
    if constexpr (requires { stored.Value(); }) {
      return stored.Value();
    } else {
      return stored;
    }
  }

 private:
  std::array<std::byte, kBytes> bytes_;
};

template <typename... Members>
inline constexpr bool detail::kIsWire<Record<Members...>> = true;

}  // namespace tpac

#endif  // TPAC_RECORD_HPP
