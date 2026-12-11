#include "zstd.hpp"

#include <zdict.h>
#include <zstd.h>
#include <zstd_errors.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "../algos.hpp"

namespace smolqlite {

namespace {

constexpr std::size_t kSamplePieceBytes = 16UZ * 1024;

auto Check(std::size_t result) -> std::size_t {
  if (ZSTD_isError(result)) {
    throw ZstdError{ZSTD_getErrorName(result)};
  }

  return result;
}

}  // namespace

ZstdDictionary::ZstdDictionary(ByteBuffer bytes)
    : bytes_(std::move(bytes)),
      id_(ZDICT_getDictID(bytes_.data(), bytes_.size())) {
  if (id_ == 0) {
    throw ZstdError{"not a zstd dictionary"};
  }
}

auto ZstdDictionary::Train(std::span<const std::span<const std::byte>> samples,
                           std::size_t maxBytes)
    -> std::optional<ZstdDictionary> {
  const auto pieces =
      samples |
      std::views::transform([](std::span<const std::byte> sample) -> auto {
        return Slices(sample, kSamplePieceBytes);
      }) |
      std::views::join | std::ranges::to<std::vector>();
  const auto sizes = pieces |
                     std::views::transform(&std::span<const std::byte>::size) |
                     std::ranges::to<std::vector>();
  const auto flat = pieces | std::views::join | std::ranges::to<ByteBuffer>();

  ByteBuffer bytes(maxBytes);
  const std::size_t size =
      ZDICT_trainFromBuffer(bytes.data(), bytes.size(), flat.data(),
                            sizes.data(), static_cast<unsigned>(sizes.size()));
  if (ZSTD_getErrorCode(size) == ZSTD_error_memory_allocation) {
    throw std::bad_alloc{};
  }

  if (ZDICT_isError(size)) {
    return std::nullopt;
  }

  bytes.resize(size);
  return ZstdDictionary{std::move(bytes)};
}

ZstdCompressor::ZstdCompressor() : ZstdCompressor(ZSTD_CLEVEL_DEFAULT) {}

ZstdCompressor::ZstdCompressor(int level)
    : cctx_(ZSTD_createCCtx()), dctx_(ZSTD_createDCtx()) {
  if (!cctx_ || !dctx_) {
    throw std::bad_alloc{};
  }

  Check(ZSTD_CCtx_setParameter(cctx_.get(), ZSTD_c_compressionLevel, level));
  Check(ZSTD_CCtx_setParameter(cctx_.get(), ZSTD_c_checksumFlag, 1));
}

ZstdCompressor::ZstdCompressor(Dictionaries dictionaries) : ZstdCompressor() {
  dictionaries_ = std::move(dictionaries);
}

void ZstdCompressor::LoadDictionary(const ZstdDictionary& dictionary) {
  const auto bytes = dictionary.Bytes();
  DDict ddict{ZSTD_createDDict(bytes.data(), bytes.size())};
  if (!ddict) {
    throw std::bad_alloc{};
  }

  Check(ZSTD_CCtx_loadDictionary(cctx_.get(), bytes.data(), bytes.size()));
  ddicts_.insert_or_assign(dictionary.Id(), std::move(ddict));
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
  const std::uint32_t dictionary_id =
      ZSTD_getDictID_fromFrame(src.data(), src.size());
  if (dictionary_id == 0) {
    return dst.first(Check(ZSTD_decompressDCtx(
        dctx_.get(), dst.data(), dst.size(), src.data(), src.size())));
  }

  return dst.first(Check(ZSTD_decompress_usingDDict(
      dctx_.get(), dst.data(), dst.size(), src.data(), src.size(),
      Dictionary(dictionary_id))));
}

auto ZstdCompressor::Dictionary(std::uint32_t dictionaryId)
    -> const ZSTD_DDict* {
  if (const auto found = ddicts_.find(dictionaryId); found != ddicts_.end()) {
    return found->second.get();
  }

  const auto dictionary = dictionaries_ ? dictionaries_(dictionaryId)
                                        : std::optional<ZstdDictionary>{};
  if (!dictionary) {
    throw ZstdError{std::format("it needs zstd dictionary {}, which is missing",
                                dictionaryId)};
  }

  const auto bytes = dictionary->Bytes();
  DDict ddict{ZSTD_createDDict(bytes.data(), bytes.size())};
  if (!ddict) {
    throw std::bad_alloc{};
  }

  return ddicts_.emplace(dictionaryId, std::move(ddict)).first->second.get();
}

void ZstdCompressor::Free::operator()(ZSTD_CCtx* ctx) const noexcept {
  ZSTD_freeCCtx(ctx);
}

void ZstdCompressor::Free::operator()(ZSTD_DCtx* ctx) const noexcept {
  ZSTD_freeDCtx(ctx);
}

void ZstdCompressor::Free::operator()(ZSTD_DDict* dict) const noexcept {
  ZSTD_freeDDict(dict);
}

}  // namespace smolqlite
