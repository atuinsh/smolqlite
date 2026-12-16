#include "zstd.hpp"

#include <zstd.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <new>
#include <optional>
#include <span>
#include <string>

#include "zstd_dictionary.hpp"

namespace smolqlite {

namespace {

auto Check(std::size_t result) -> std::size_t {
  if (ZSTD_isError(result)) {
    throw ZstdError{ZSTD_getErrorName(result)};
  }

  return result;
}

}  // namespace

ZstdCompressor::ZstdCompressor() : ZstdCompressor(ZSTD_CLEVEL_DEFAULT) {}

ZstdCompressor::ZstdCompressor(int level) : cctx_(ZSTD_createCCtx()) {
  if (!cctx_) {
    throw std::bad_alloc{};
  }

  Check(ZSTD_CCtx_setParameter(cctx_.get(), ZSTD_c_compressionLevel, level));
  Check(ZSTD_CCtx_setParameter(cctx_.get(), ZSTD_c_checksumFlag, 1));
}

void ZstdCompressor::CompressWith(const ZstdDictionary& dictionary) {
  const auto bytes = dictionary.Bytes();
  Check(ZSTD_CCtx_loadDictionary(cctx_.get(), bytes.data(), bytes.size()));
}

auto ZstdCompressor::CompressBound(std::size_t size) const -> std::size_t {
  return Check(ZSTD_compressBound(size));
}

auto ZstdCompressor::Compress(std::span<const std::byte> src,
                              std::span<std::byte> dst)
    -> std::span<std::byte> {
  return dst.first(Check(ZSTD_compress2(cctx_.get(), dst.data(), dst.size(),
                                        src.data(), src.size())));
}

void ZstdCompressor::Free::operator()(ZSTD_CCtx* ctx) const noexcept {
  ZSTD_freeCCtx(ctx);
}

namespace detail {

ZstdDecodeContext::ZstdDecodeContext() : dctx_(ZSTD_createDCtx()) {
  if (!dctx_) {
    throw std::bad_alloc{};
  }
}

auto ZstdDecodeContext::RequiredDictionary(std::span<const std::byte> src)
    -> std::optional<DictionaryId> {
  return DictionaryId::Of(ZSTD_getDictID_fromFrame(src.data(), src.size()));
}

auto ZstdDecodeContext::HasDictionary(DictionaryId dictionaryId) const noexcept
    -> bool {
  return ddict_ && DictionaryId::Of(ZSTD_getDictID_fromDDict(ddict_.get())) ==
                       dictionaryId;
}

void ZstdDecodeContext::Prepare(const ZstdDictionary& dictionary) {
  const auto bytes = dictionary.Bytes();
  ddict_.reset(ZSTD_createDDict(bytes.data(), bytes.size()));
  if (!ddict_) {
    throw std::bad_alloc{};
  }
}

auto ZstdDecodeContext::DecompressedSize(std::span<const std::byte> src)
    -> std::size_t {
  const std::uint64_t size = ZSTD_getFrameContentSize(src.data(), src.size());
  if (size == ZSTD_CONTENTSIZE_ERROR) {
    throw ZstdError{"not a zstd frame"};
  }

  if (size == ZSTD_CONTENTSIZE_UNKNOWN) {
    throw ZstdError{"zstd frame does not record its decompressed size"};
  }

  return size;
}

auto ZstdDecodeContext::DecodeFrame(std::span<const std::byte> src,
                                    std::span<std::byte> dst,
                                    std::optional<DictionaryId> dictionaryId)
    -> std::span<std::byte> {
  if (!dictionaryId) {
    return dst.first(Check(ZSTD_decompressDCtx(
        dctx_.get(), dst.data(), dst.size(), src.data(), src.size())));
  }

  if (!HasDictionary(dictionaryId.value())) {
    throw ZstdError{
        std::format("missing zstd dictionary {}", dictionaryId.value())};
  }

  return dst.first(
      Check(ZSTD_decompress_usingDDict(dctx_.get(), dst.data(), dst.size(),
                                       src.data(), src.size(), ddict_.get())));
}

void ZstdDecodeContext::Free::operator()(ZSTD_DCtx* ctx) const noexcept {
  ZSTD_freeDCtx(ctx);
}

void ZstdDecodeContext::Free::operator()(ZSTD_DDict* dict) const noexcept {
  ZSTD_freeDDict(dict);
}

}  // namespace detail

}  // namespace smolqlite
