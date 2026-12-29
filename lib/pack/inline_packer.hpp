#ifndef SMOLQLITE_PACK_INLINE_PACKER_HPP
#define SMOLQLITE_PACK_INLINE_PACKER_HPP

#include "chunk_writer.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"

namespace smolqlite::pack {

struct ColumnPass;

class InlinePacker {
 public:
  InlinePacker(ColumnPass& pass, const Tier& tier)
      : pass_(pass), writer_(pass, TierId{0}, tier) {}

  [[nodiscard]] auto PackIdleGroups(
      const tables::Checkpoints::Checkpoint& cutoff) -> bool;

 private:
  [[nodiscard]] auto PackGroup(const tables::Merged::IdleGroup& idle,
                               const tables::Checkpoints::Checkpoint& cutoff)
      -> bool;

  ColumnPass& pass_;
  ChunkWriter writer_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_INLINE_PACKER_HPP
