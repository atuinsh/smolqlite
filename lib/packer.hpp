#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "tables/chunks.hpp"
#include "tables/dead.hpp"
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
    std::int64_t Tier;
    std::size_t ChunkSizeBytes;
    int Level;
    std::chrono::steady_clock::time_point Deadline;
    sqlextpp::TextEncoding Encoding;
  };

  Packer(tables::Merged merged, tables::Chunks chunks, tables::Dead dead,
         ChunkCache& cache, const Options& options);

  [[nodiscard]] auto PackIdleGroups(const sqlextpp::AnyValue& counter) -> Pass;

  [[nodiscard]] auto PromoteIdleGroups(const sqlextpp::AnyValue& counter)
      -> Pass;

 private:
  [[nodiscard]] auto PackGroup(const sqlextpp::AnyValue& group,
                               const sqlextpp::AnyValue& counter) -> bool;

  [[nodiscard]] auto PromoteGroup(const sqlextpp::AnyValue& group,
                                  const sqlextpp::AnyValue& counter) -> bool;

  void Write(const sqlextpp::AnyValue& group, const sqlextpp::AnyValue& counter,
             std::span<const Chunk::OrderedRow> rows);

  tables::Merged merged_;
  tables::Chunks chunks_;
  tables::Dead dead_;
  ChunkCache& cache_;
  std::int64_t tier_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  sqlextpp::TextEncoding encoding_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
