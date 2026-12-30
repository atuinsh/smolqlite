#ifndef SMOLQLITE_PACK_REPACKER_HPP
#define SMOLQLITE_PACK_REPACKER_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "chunk_builder.hpp"
#include "chunk_writer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dictionaries.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite {
class Tier;
struct TierId;
}  // namespace smolqlite

namespace smolqlite::pack {

struct ColumnPass;

class Repacker {
 public:
  Repacker(ColumnPass& pass, TierId target, const Tier& tier);

  /// Throw if a group's chunks overlap, or if a range is reversed.
  static void ValidateRanges(std::span<const tables::Chunks::Source> sources);

  [[nodiscard]] auto NewChunk() const -> ChunkBuilder {
    return writer_.NewChunk();
  }

  /// Whether the group's ranges are valid and the chunk decodes to its own.
  [[nodiscard]] auto Intact(std::span<const tables::Chunks::Source> sources,
                            const tables::Chunks::Extent& extent) -> bool;

  void Repack(const sqlextpp::AnyValue& group,
              const tables::Chunks::Source& source, std::ptrdiff_t gap,
              ChunkBuilder& pending);

  /// Rewrite a chunk without its dead rows, or keep it if every row is live.
  /// Return whether the chunk changed.
  auto Reclaim(const sqlextpp::AnyValue& group,
               const tables::Chunks::Source& source) -> bool;

  void Flush(const sqlextpp::AnyValue& group, const ChunkBuilder& pending);

 private:
  [[nodiscard]] auto LiveOrders(const sqlextpp::AnyValue& group,
                                tables::Chunks::Range orders)
      -> std::vector<std::int64_t>;

  [[nodiscard]] auto Decode(const tables::Chunks::Extent& extent) -> Chunk;

  void Rewrite(const sqlextpp::AnyValue& group,
               const tables::Chunks::Source& source, const Chunk& chunk,
               std::span<const std::int64_t> live, std::ptrdiff_t gap,
               ChunkBuilder& pending);

  ColumnPass& pass_;
  ChunkWriter writer_;
  ZstdDecoder<tables::Dictionaries> decoder_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_REPACKER_HPP
