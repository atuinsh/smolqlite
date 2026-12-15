#include "zstd_dictionary.hpp"

#include <zdict.h>
#include <zstd.h>
#include <zstd_errors.h>

#include <cstddef>
#include <new>
#include <optional>
#include <span>
#include <utility>

#include "smolqlite/buffer.hpp"
#include "zstd.hpp"

namespace smolqlite {

ZstdDictionary::ZstdDictionary(ByteBuffer bytes)
    : bytes_(std::move(bytes)),
      id_(ZDICT_getDictID(bytes_.data(), bytes_.size())) {
  if (id_ == 0 ||
      ZDICT_isError(ZDICT_getDictHeaderSize(bytes_.data(), bytes_.size()))) {
    throw ZstdError{"invalid zstd dictionary"};
  }
}

void ZstdTrainer::Add(std::span<const std::byte> sample) {
  samples_.append_range(sample);
  sizes_.push_back(sample.size());
}

auto ZstdTrainer::Train(std::size_t maxBytes) const
    -> std::optional<ZstdDictionary> {
  ByteBuffer bytes(maxBytes);
  const auto size = ZDICT_trainFromBuffer(bytes.data(), bytes.size(),
                                          samples_.data(), sizes_.data(),
                                          static_cast<unsigned>(sizes_.size()));

  if (ZSTD_getErrorCode(size) == ZSTD_error_memory_allocation) {
    throw std::bad_alloc{};
  }

  if (ZDICT_isError(size)) {
    return std::nullopt;
  }

  bytes.resize(size);
  return ZstdDictionary{std::move(bytes)};
}

}  // namespace smolqlite
