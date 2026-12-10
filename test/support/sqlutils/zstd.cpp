#include "sqlutils/zstd.hpp"

#include <zstd.h>

#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace smolqlite::sqlutils {

namespace {

auto Check(std::size_t result) -> std::size_t {
  if (ZSTD_isError(result)) {
    throw std::runtime_error{ZSTD_getErrorName(result)};
  }

  return result;
}

}  // namespace

auto Zstd::operator()(std::optional<std::span<const std::byte>> blob,
                      int level) const
    -> std::optional<std::vector<std::byte>> {
  if (!blob) {
    return std::nullopt;
  }

  std::vector<std::byte> frame(ZSTD_compressBound(blob->size()));
  frame.resize(Check(ZSTD_compress(frame.data(), frame.size(), blob->data(),
                                   blob->size(), level)));
  return frame;
}

auto Unzstd::operator()(std::optional<std::span<const std::byte>> frame) const
    -> std::optional<std::vector<std::byte>> {
  if (!frame) {
    return std::nullopt;
  }

  std::vector<std::byte> blob(
      Check(ZSTD_getFrameContentSize(frame->data(), frame->size())));
  Check(
      ZSTD_decompress(blob.data(), blob.size(), frame->data(), frame->size()));
  return blob;
}

}  // namespace smolqlite::sqlutils
