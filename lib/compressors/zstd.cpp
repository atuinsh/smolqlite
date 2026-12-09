#include "zstd.hpp"

#include <zstd.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <span>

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

ZstdCompressor::ZstdCompressor(int level)
    : cctx_(ZSTD_createCCtx()), dctx_(ZSTD_createDCtx()) {
  if (!cctx_ || !dctx_) {
    throw std::bad_alloc{};
  }

  Check(ZSTD_CCtx_setParameter(cctx_.get(), ZSTD_c_compressionLevel, level));
  Check(ZSTD_CCtx_setParameter(cctx_.get(), ZSTD_c_checksumFlag, 1));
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

auto ZstdCompressor::DecompressedSize(std::span<const std::byte> src) const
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

auto ZstdCompressor::Decompress(std::span<const std::byte> src,
                                std::span<std::byte> dst)
    -> std::span<std::byte> {
  return dst.first(Check(ZSTD_decompressDCtx(
      dctx_.get(), dst.data(), dst.size(), src.data(), src.size())));
}

void ZstdCompressor::Free::operator()(ZSTD_CCtx* ctx) const noexcept {
  ZSTD_freeCCtx(ctx);
}

void ZstdCompressor::Free::operator()(ZSTD_DCtx* ctx) const noexcept {
  ZSTD_freeDCtx(ctx);
}

}  // namespace smolqlite
