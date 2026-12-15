#ifndef SMOLQLITE_PACK_INLINE_PACKER_HPP
#define SMOLQLITE_PACK_INLINE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace sqlextpp {
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {

class ChunkCache;

}  // namespace smolqlite

namespace smolqlite::pack {

class InlinePacker {
 public:
  enum class Pass : std::uint8_t { kFinished, kOutOfTime };

  template <typename Duration>
  InlinePacker(
      tables::Merged merged, tables::Chunks chunks, tables::Dead dead,
      ChunkCache& cache, const Tier& tier, sqlextpp::TextEncoding encoding,
      std::chrono::time_point<std::chrono::steady_clock, Duration> deadline)
      : merged_(std::move(merged)),
        chunks_(chunks),
        dead_(dead),
        cache_(cache),
        chunk_size_bytes_(tier.ChunkSizeBytes()),
        deadline_(
            std::chrono::ceil<std::chrono::steady_clock::duration>(deadline)),
        encoding_(encoding),
        zstd_(tier.Level()) {}

  [[nodiscard]] auto PackIdleGroups(const sqlextpp::AnyValue& counter) -> Pass;

 private:
  [[nodiscard]] auto PackGroup(const sqlextpp::AnyValue& group) -> bool;

  void Write(const sqlextpp::AnyValue& group,
             std::span<const Chunk::OrderedRow> rows);

  tables::Merged merged_;
  tables::Chunks chunks_;
  tables::Dead dead_;
  ChunkCache& cache_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  sqlextpp::TextEncoding encoding_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_INLINE_PACKER_HPP
