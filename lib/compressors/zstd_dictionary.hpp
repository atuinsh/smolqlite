#ifndef SMOLQLITE_COMPRESSORS_ZSTD_DICTIONARY_HPP
#define SMOLQLITE_COMPRESSORS_ZSTD_DICTIONARY_HPP

#include <fmt/format.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "smolqlite/buffer.hpp"

namespace smolqlite {

class DictionaryId {
 public:
  [[nodiscard]] static constexpr auto Of(std::uint32_t value) noexcept
      -> std::optional<DictionaryId> {
    return value == 0 ? std::nullopt : std::optional{DictionaryId{value}};
  }

  [[nodiscard]] constexpr auto Value() const noexcept -> std::uint32_t {
    return value_;
  }

  [[nodiscard]] friend constexpr auto operator==(DictionaryId,
                                                 DictionaryId) noexcept
      -> bool = default;

 private:
  [[nodiscard]] constexpr explicit DictionaryId(std::uint32_t value) noexcept
      : value_(value) {}

  std::uint32_t value_;
};

}  // namespace smolqlite

template <>
struct fmt::formatter<smolqlite::DictionaryId> : fmt::formatter<std::uint32_t> {
  constexpr auto format(smolqlite::DictionaryId dictionaryId, auto& ctx) const {
    return fmt::formatter<std::uint32_t>::format(dictionaryId.Value(), ctx);
  }
};

namespace smolqlite {

/// The same trained bytes can be prepared at different compression levels.
class ZstdDictionary {
 public:
  explicit ZstdDictionary(ByteBuffer bytes);

  [[nodiscard]] auto Id() const noexcept -> DictionaryId { return id_; }

  [[nodiscard]] auto Bytes() const noexcept -> std::span<const std::byte> {
    return bytes_;
  }

 private:
  ByteBuffer bytes_;
  DictionaryId id_;
};

/// zstd expects one contiguous buffer and a length for each sample.
class ZstdTrainer {
 public:
  void Add(std::span<const std::byte> sample);

  [[nodiscard]] auto Train(std::size_t maxBytes) const
      -> std::optional<ZstdDictionary>;

 private:
  ByteBuffer samples_;
  std::vector<std::size_t> sizes_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_COMPRESSORS_ZSTD_DICTIONARY_HPP
