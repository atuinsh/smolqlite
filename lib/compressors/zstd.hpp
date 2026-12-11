#ifndef SMOLQLITE_COMPRESSORS_ZSTD_HPP
#define SMOLQLITE_COMPRESSORS_ZSTD_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>

#include "../buffer.hpp"
#include "compressors.hpp"

// NOLINTBEGIN(readability-identifier-naming)
struct ZSTD_CCtx_s;
struct ZSTD_DCtx_s;
struct ZSTD_DDict_s;
// NOLINTEND(readability-identifier-naming)

namespace smolqlite {

struct ZstdError final : public CompressorError {
  using CompressorError::CompressorError;
};

class ZstdDictionary {
 public:
  [[nodiscard]] explicit ZstdDictionary(ByteBuffer bytes);

  [[nodiscard]] static auto Train(
      std::span<const std::span<const std::byte>> samples, std::size_t maxBytes)
      -> std::optional<ZstdDictionary>;

  [[nodiscard]] auto Id() const noexcept -> std::uint32_t { return id_; }

  [[nodiscard]] auto Bytes() const noexcept -> std::span<const std::byte> {
    return bytes_;
  }

 private:
  ByteBuffer bytes_;
  std::uint32_t id_;
};

struct ZstdCompressor {
  using Dictionaries =
      std::function<std::optional<ZstdDictionary>(std::uint32_t dictionaryId)>;

  ZstdCompressor();
  explicit ZstdCompressor(int level);
  explicit ZstdCompressor(Dictionaries dictionaries);

  void LoadDictionary(const ZstdDictionary& dictionary);

  [[nodiscard]] auto CompressBound(std::size_t size) const -> std::size_t;
  [[nodiscard]] auto Compress(std::span<const std::byte> src,
                              std::span<std::byte> dst) -> std::span<std::byte>;
  [[nodiscard]] auto DecompressedSize(std::span<const std::byte> src) const
      -> std::size_t;
  [[nodiscard]] auto Decompress(std::span<const std::byte> src,
                                std::span<std::byte> dst)
      -> std::span<std::byte>;

 private:
  // IWYU pragma: no_forward_declare smolqlite::ZstdCompressor::Free
  struct Free {
    void operator()(ZSTD_CCtx_s* ctx) const noexcept;
    void operator()(ZSTD_DCtx_s* ctx) const noexcept;
    void operator()(ZSTD_DDict_s* dict) const noexcept;
  };

  using DDict = std::unique_ptr<ZSTD_DDict_s, Free>;

  [[nodiscard]] auto Dictionary(std::uint32_t dictionaryId)
      -> const ZSTD_DDict_s*;

  std::unique_ptr<ZSTD_CCtx_s, Free> cctx_;
  std::unique_ptr<ZSTD_DCtx_s, Free> dctx_;
  Dictionaries dictionaries_;
  std::unordered_map<std::uint32_t, DDict> ddicts_;
};

static_assert(Compressor<ZstdCompressor>);

}  // namespace smolqlite

#endif  // SMOLQLITE_COMPRESSORS_ZSTD_HPP
