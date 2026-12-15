#ifndef SMOLQLITE_PACK_PROMOTER_HPP
#define SMOLQLITE_PACK_PROMOTER_HPP

#include <cstddef>

#include "chunk_writer.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

class ChunkBuilder;
struct ColumnPass;

class Promoter {
 public:
  Promoter(ColumnPass& pass, TierId target, const Tier& tier)
      : pass_(pass), target_(target), writer_(pass, target, tier) {}

  [[nodiscard]] auto PromoteIdleGroups(
      const tables::Checkpoints::Checkpoint& cutoff) -> bool;

 private:
  [[nodiscard]] auto PromoteGroup(const sqlextpp::AnyValue& group) -> bool;

  void CopyLiveRows(const sqlextpp::AnyValue& group,
                    const tables::Chunks::Source& source, std::ptrdiff_t gap,
                    ChunkBuilder& pending);

  ColumnPass& pass_;
  TierId target_;
  ChunkWriter writer_;
  ZstdCompressor decoder_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_PROMOTER_HPP
