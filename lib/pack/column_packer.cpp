#include "column_packer.hpp"

#include <cstddef>
#include <cstdint>

#include "column_pass.hpp"
#include "inline_packer.hpp"
#include "promoter.hpp"
#include "smolqlite/tier.hpp"

namespace smolqlite::pack {

auto ColumnPacker::Pack(ColumnPass& pass, const Schedule& schedule) const
    -> bool {
  const auto& cutoffs = schedule.Cutoffs;
  pass.Chunks.EnsureTiering(cutoffs.front());
  InlinePacker inline_packer{pass, tiers_.front()};
  if (!inline_packer.PackIdleGroups(cutoffs.front())) {
    return false;
  }

  // Coldest first so a group eligible for several tiers is rewritten once.
  for (std::size_t count = cutoffs.size(); count > 1; --count) {
    const auto index = count - 1;
    Promoter promoter{pass, TierId{static_cast<std::int64_t>(index)},
                      tiers_[index]};
    if (!promoter.PromoteIdleGroups(cutoffs[index])) {
      return false;
    }
  }
  return true;
}

}  // namespace smolqlite::pack
