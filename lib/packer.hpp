#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "tables/chunks.hpp"
#include "tables/dead.hpp"
#include "tables/dictionaries.hpp"
#include "tables/merged.hpp"

namespace sqlextpp {
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {

class ChunkCache;

class Packer {
 public:
  enum class Pass : std::uint8_t { kFinished, kOutOfTime };

  struct Options {
    std::size_t ChunkSizeBytes;
    int Level;
    std::chrono::steady_clock::time_point Deadline;
    sqlextpp::TextEncoding Encoding;
  };

  Packer(tables::Merged merged, tables::Chunks chunks, tables::Dead dead,
         tables::Dictionaries dictionaries, ChunkCache& cache,
         const Options& options);

  [[nodiscard]] auto PackIdleGroups(const sqlextpp::AnyValue& counter) -> Pass;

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
  tables::Dead dead_;
  tables::Dictionaries dictionaries_;
  ChunkCache& cache_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  sqlextpp::TextEncoding encoding_;
  ZstdCompressor zstd_;
  std::optional<Training> training_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
