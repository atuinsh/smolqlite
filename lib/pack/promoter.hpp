#ifndef SMOLQLITE_PACK_PROMOTER_HPP
#define SMOLQLITE_PACK_PROMOTER_HPP

#include "repacker.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

struct ColumnPass;

class Promoter {
 public:
  Promoter(ColumnPass& pass, TierId target, const Tier& tier)
      : pass_(pass), target_(target), repacker_(pass, target, tier) {}

  [[nodiscard]] auto PromoteIdleGroups(
      const tables::Checkpoints::Checkpoint& cutoff) -> bool;

 private:
  [[nodiscard]] auto PromoteGroup(const sqlextpp::AnyValue& group) -> bool;

  ColumnPass& pass_;
  TierId target_;
  Repacker repacker_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_PROMOTER_HPP
