#ifndef SMOLQLITE_COMPRESSORS_ZSTD_DICTIONARY_HPP
#define SMOLQLITE_COMPRESSORS_ZSTD_DICTIONARY_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "smolqlite/buffer.hpp"

namespace smolqlite {

/// The same trained bytes can be prepared at different compression levels.
class ZstdDictionary {
 public:
  explicit ZstdDictionary(ByteBuffer bytes);

  [[nodiscard]] auto Id() const noexcept -> std::uint32_t { return id_; }

  [[nodiscard]] auto Bytes() const noexcept -> std::span<const std::byte> {
    return bytes_;
  }

 private:
  ByteBuffer bytes_;
  std::uint32_t id_;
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
