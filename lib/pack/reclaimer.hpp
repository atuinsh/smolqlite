#ifndef SMOLQLITE_PACK_RECLAIMER_HPP
#define SMOLQLITE_PACK_RECLAIMER_HPP

#include <map>
#include <span>

#include "repacker.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

struct ColumnPass;

/// Removes deleted and overwritten rows from the chunks that still hold them.
class Reclaimer {
 public:
  Reclaimer(ColumnPass& pass, std::span<const Tier> tiers)
      : pass_(pass), tiers_(tiers) {}

  [[nodiscard]] auto ReclaimDeadRows() -> bool;

 private:
  [[nodiscard]] auto ReclaimGroup(const sqlextpp::AnyValue& group) -> bool;

  [[nodiscard]] auto RepackerFor(TierId tier) -> Repacker&;

  ColumnPass& pass_;
  std::span<const Tier> tiers_;
  std::map<TierId, Repacker> repackers_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_RECLAIMER_HPP
