#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <variant>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "tables/tables.hpp"

namespace smolqlite {

class Packer {
 public:
  struct Options {
    std::size_t ChunkSizeBytes;
    int Level;
    std::chrono::steady_clock::time_point Deadline;
  };

  Packer(tables::Merged merged, tables::Chunks chunks,
         tables::Dictionaries dictionaries, const Options& options);

  void PackIdleGroups(const sqlextpp::AnyValue& counter);

 private:
  struct Counting {
    std::size_t StoredBytes;
  };

  struct Settled {};

  using Training = std::variant<Counting, Settled>;

  [[nodiscard]] auto PackGroup(const sqlextpp::AnyValue& group) -> bool;

  void Write(const sqlextpp::AnyValue& group,
             std::span<const Chunk::OrderedRow> rows);

  [[nodiscard]] auto Load() -> Training;

  [[nodiscard]] auto Wrote(Training training, std::size_t storedBytes)
      -> Training;

  void Train();

  tables::Merged merged_;
  tables::Chunks chunks_;
  tables::Dictionaries dictionaries_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  ZstdCompressor zstd_;
  std::optional<Training> training_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
