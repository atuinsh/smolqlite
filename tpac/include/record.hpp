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

  constexpr explicit Record(
      detail::ValueOf<typename Members::WireType>... values) {
    (Put<Members>(values), ...);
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

  [[nodiscard]] constexpr auto Bytes() const noexcept
      -> const std::array<std::byte, kBytes>& {
    static_assert(sizeof(Record) == kBytes);

    return bytes_;
  }

  [[nodiscard]] constexpr auto Bytes() noexcept
      -> std::array<std::byte, kBytes>& {
    static_assert(sizeof(Record) == kBytes);

    return bytes_;
  }

 private:
  template <typename M>
  constexpr void Put(detail::ValueOf<typename M::WireType> value) {
    using Stored = M::WireType;

    // TODO(markovejnovic): I couldn't figure out how to get rid of this. It
    //                      gets optimized anyway on my machine.
    //
    //                      I'm sure that's a good idea...
    std::ranges::copy(
        std::bit_cast<std::array<std::byte, sizeof(Stored)>>(Stored{value}),
        std::span{bytes_}
            .template subspan<kOffset<M>, sizeof(Stored)>()
            .begin());
  }

  std::array<std::byte, kBytes> bytes_;
};

template <typename... Members>
inline constexpr bool detail::kIsWire<Record<Members...>> = true;

}  // namespace tpac

#endif  // TPAC_RECORD_HPP
