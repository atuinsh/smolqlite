#include "column_dictionary.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <span>

#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "smolqlite/tables/chunks.hpp"

namespace smolqlite::pack {

namespace {

constexpr std::size_t kStoredBytesBeforeTraining = 1024UZ * 1024;
constexpr std::size_t kSampleBytes = 4UZ * 1024 * 1024;
constexpr std::size_t kPieceBytes = 16UZ * 1024;
constexpr std::size_t kDictionaryBytes = 112UZ * 1024;

[[nodiscard]] auto Train(const tables::Chunks& chunks)
    -> std::optional<ZstdDictionary> {
  ZstdTrainer trainer;
  ZstdDecoder decoder;
  std::size_t remaining = kSampleBytes;

  const auto sample = [&](std::span<const std::byte> stored) -> bool {
    const auto decoded = Chunk::Decompress(stored, decoder);
    const auto prefix =
        std::span{decoded}.first(std::min(remaining, decoded.size()));

    std::ranges::for_each(
        Slices(prefix, kPieceBytes),
        [&](std::span<const std::byte> piece) -> void { trainer.Add(piece); });

    remaining -= prefix.size();
    return remaining != 0;
  };

  static_cast<void>(std::ranges::all_of(chunks.Newest(), sample));
  return trainer.Train(kDictionaryBytes);
}

}  // namespace

auto ColumnDictionary::ForWrite(const tables::Chunks& chunks)
    -> const std::optional<ZstdDictionary>& {
  if (!loaded_) {
    dictionary_ = dictionaries_.Load();
    loaded_ = true;

    if (!dictionary_) {
      bytes_until_training_ =
          kStoredBytesBeforeTraining -
          chunks.StoredBytesUpTo(kStoredBytesBeforeTraining);
    }
  }

  return dictionary_;
}

void ColumnDictionary::DropUnused(const tables::Chunks& chunks) {
  if (!chunks.Empty()) {
    return;
  }

  dictionaries_.Clear();
  loaded_ = false;
}

void ColumnDictionary::Removed(std::size_t bytes) {
  if (bytes_until_training_) {
    *bytes_until_training_ += bytes;
  }
}

auto ColumnDictionary::Wrote(const tables::Chunks& chunks, std::size_t bytes)
    -> bool {
  if (!bytes_until_training_) {
    return false;
  }

  if (bytes < *bytes_until_training_) {
    *bytes_until_training_ -= bytes;
    return false;
  }

  bytes_until_training_.reset();
  dictionary_ = Train(chunks);

  if (dictionary_) {
    dictionaries_.Insert(*dictionary_);
    trained_ = true;
  }
  return dictionary_.has_value();
}

}  // namespace smolqlite::pack
