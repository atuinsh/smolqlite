#include "zstd_dictionary.hpp"

#include <zdict.h>
#include <zstd.h>
#include <zstd_errors.h>

#include <cstddef>
#include <new>
#include <optional>
#include <span>
#include <utility>

#include "smolqlite/algos.hpp"
#include "smolqlite/buffer.hpp"
#include "zstd.hpp"

namespace smolqlite {

namespace {

[[nodiscard]] auto ReadId(std::span<const std::byte> bytes) -> DictionaryId {
  const auto dictionary_id =
      DictionaryId::Of(ZDICT_getDictID(bytes.data(), bytes.size()));
  if (!dictionary_id ||
      ZDICT_isError(ZDICT_getDictHeaderSize(bytes.data(), bytes.size()))) {
    throw ZstdError{"invalid zstd dictionary"};
  }

  return dictionary_id.value();
}

}  // namespace

ZstdDictionary::ZstdDictionary(ByteBuffer bytes)
    : bytes_(std::move(bytes)), id_(ReadId(bytes_)) {}

void ZstdTrainer::Add(std::span<const std::byte> sample) {
  AppendRange(samples_, sample);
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
