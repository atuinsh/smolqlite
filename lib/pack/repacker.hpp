#ifndef SMOLQLITE_PACK_REPACKER_HPP
#define SMOLQLITE_PACK_REPACKER_HPP

#include <cstddef>

#include "chunk_builder.hpp"
#include "chunk_writer.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dictionaries.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

struct ColumnPass;

/// Replaces chunks with new ones that hold only their live rows.
class Repacker {
 public:
  Repacker(ColumnPass& pass, TierId target, const Tier& tier);

  [[nodiscard]] auto NewChunk() const -> ChunkBuilder {
    return writer_.NewChunk();
  }

  void Repack(const sqlextpp::AnyValue& group,
              const tables::Chunks::Source& source, std::ptrdiff_t gap,
              ChunkBuilder& pending);

  void Flush(const sqlextpp::AnyValue& group, const ChunkBuilder& pending);

 private:
  ColumnPass& pass_;
  ChunkWriter writer_;
  ZstdDecoder<tables::Dictionaries> decoder_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_REPACKER_HPP
