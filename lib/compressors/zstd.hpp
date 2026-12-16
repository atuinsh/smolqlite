#ifndef SMOLQLITE_COMPRESSORS_ZSTD_HPP
#define SMOLQLITE_COMPRESSORS_ZSTD_HPP

#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <utility>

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

class ZstdCompressor {
 public:
  ZstdCompressor();
  explicit ZstdCompressor(int level);

  void CompressWith(const ZstdDictionary& dictionary);

  [[nodiscard]] auto CompressBound(std::size_t size) const -> std::size_t;
  [[nodiscard]] auto Compress(std::span<const std::byte> src,
                              std::span<std::byte> dst) -> std::span<std::byte>;

 private:
  // IWYU pragma: no_forward_declare smolqlite::ZstdCompressor::Free
  struct Free {
    void operator()(ZSTD_CCtx_s* ctx) const noexcept;
  };

  std::unique_ptr<ZSTD_CCtx_s, Free> cctx_;
};

namespace detail {

struct NoDictionary {
  [[nodiscard]] auto Load() const -> std::optional<ZstdDictionary> {
    return std::nullopt;
  }
};

class ZstdDecodeContext {
 public:
  ZstdDecodeContext();

  [[nodiscard]] static auto DecompressedSize(std::span<const std::byte> src)
      -> std::size_t;
  [[nodiscard]] static auto RequiredDictionary(std::span<const std::byte> src)
      -> std::optional<DictionaryId>;

  [[nodiscard]] auto HasDictionary(DictionaryId dictionaryId) const noexcept
      -> bool;

  void Prepare(const ZstdDictionary& dictionary);
  void ClearDictionary() noexcept { ddict_.reset(); }

  [[nodiscard]] auto DecodeFrame(std::span<const std::byte> src,
                                 std::span<std::byte> dst,
                                 std::optional<DictionaryId> dictionaryId)
      -> std::span<std::byte>;

 private:
  // IWYU pragma: no_forward_declare smolqlite::detail::ZstdDecodeContext::Free
  struct Free {
    void operator()(ZSTD_DCtx_s* ctx) const noexcept;
    void operator()(ZSTD_DDict_s* dict) const noexcept;
  };

  std::unique_ptr<ZSTD_DCtx_s, Free> dctx_;
  std::unique_ptr<ZSTD_DDict_s, Free> ddict_;
};

}  // namespace detail

template <typename Source>
concept DictionarySource = requires(const Source& source) {
  { source.Load() } -> std::same_as<std::optional<ZstdDictionary>>;
};

template <DictionarySource Source = detail::NoDictionary>
class ZstdDecoder {
 public:
  explicit ZstdDecoder(Source source = {}) : source_(std::move(source)) {}

  void ClearDictionary() noexcept { context_.ClearDictionary(); }

  [[nodiscard]] auto DecompressedSize(std::span<const std::byte> src) const
      -> std::size_t {
    return detail::ZstdDecodeContext::DecompressedSize(src);
  }

  [[nodiscard]] auto Decompress(std::span<const std::byte> src,
                                std::span<std::byte> dst)
      -> std::span<std::byte> {
    const auto dictionary_id =
        detail::ZstdDecodeContext::RequiredDictionary(src);
    if (dictionary_id && !context_.HasDictionary(dictionary_id.value())) {
      if (const auto dictionary = source_.Load()) {
        context_.Prepare(*dictionary);
      }
    }

    return context_.DecodeFrame(src, dst, dictionary_id);
  }

 private:
  [[no_unique_address]] Source source_;
  detail::ZstdDecodeContext context_;
};

static_assert(Compressor<ZstdCompressor>);
static_assert(Decompressor<ZstdDecoder<>>);

}  // namespace smolqlite

#endif  // SMOLQLITE_COMPRESSORS_ZSTD_HPP
