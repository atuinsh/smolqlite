#ifndef SMOLQLITE_PACK_CHUNK_WRITER_HPP
#define SMOLQLITE_PACK_CHUNK_WRITER_HPP

#include "chunk_builder.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

struct ColumnPass;

class ChunkWriter {
 public:
  ChunkWriter(ColumnPass& pass, TierId tierId, const Tier& tier)
      : pass_(pass), tier_id_(tierId), tier_(tier), zstd_(tier.Level()) {}

  [[nodiscard]] auto NewChunk() const -> ChunkBuilder {
    return ChunkBuilder{tier_.ChunkSizeBytes()};
  }

  void Write(const sqlextpp::AnyValue& group, const ChunkBuilder& builder);

 private:
  ColumnPass& pass_;
  TierId tier_id_;
  Tier tier_;

  ZstdCompressor zstd_;
  bool using_dictionary_ = false;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_CHUNK_WRITER_HPP
