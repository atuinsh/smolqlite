#ifndef SMOLQLITE_COMPRESSORS_ZSTD_HPP
#define SMOLQLITE_COMPRESSORS_ZSTD_HPP

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>

#include "compressors.hpp"
#include "zstd_dictionary.hpp"

// NOLINTBEGIN(readability-identifier-naming)
struct ZSTD_CCtx_s;
struct ZSTD_DCtx_s;
struct ZSTD_DDict_s;
// NOLINTEND(readability-identifier-naming)

namespace smolqlite {

struct ZstdError final : public CompressorError {
  using CompressorError::CompressorError;
};

struct ZstdCompressor {
  using DictionaryLoader = std::function<std::optional<ZstdDictionary>()>;

  ZstdCompressor();
  explicit ZstdCompressor(int level);
  explicit ZstdCompressor(DictionaryLoader load);

  void CompressWith(const ZstdDictionary& dictionary);
  void ClearDecoderDictionary() noexcept { ddict_.reset(); }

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

  std::unique_ptr<ZSTD_CCtx_s, Free> cctx_;
  std::unique_ptr<ZSTD_DCtx_s, Free> dctx_;

  DictionaryLoader load_;
  std::unique_ptr<ZSTD_DDict_s, Free> ddict_;
};

static_assert(Compressor<ZstdCompressor>);

}  // namespace smolqlite

#endif  // SMOLQLITE_COMPRESSORS_ZSTD_HPP
