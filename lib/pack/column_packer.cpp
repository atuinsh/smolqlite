#include "column_packer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>

#include "column_pass.hpp"
#include "inline_packer.hpp"
#include "promoter.hpp"
#include "reclaimer.hpp"
#include "smolqlite/tier.hpp"

namespace smolqlite::pack {

auto ColumnPacker::Pack(ColumnPass& pass, const Schedule& schedule) const
    -> bool {
  const auto& cutoffs = schedule.Cutoffs;
  pass.Chunks.EnsureTiering(cutoffs.front());
  pass.Chunks.EnsureRowCounts();

  Reclaimer reclaimer{pass, tiers_};
  if (!reclaimer.ReclaimDeadRows() || !reclaimer.ReclaimLostRows()) {
    return false;
  }
  pass.Dictionary.DropUnused(pass.Chunks);

  const bool trained = pass.Dictionary.Trained();
  InlinePacker inline_packer{pass, tiers_.front()};
  if (!inline_packer.PackIdleGroups(cutoffs.front())) {
    return false;
  }

  // Coldest first so a group eligible for several tiers is rewritten once.
  const auto targets =
      std::views::iota(1UZ, cutoffs.size()) | std::views::reverse;
  const bool promoted =
      std::ranges::all_of(targets, [&](std::size_t index) -> bool {
        Promoter promoter{pass, TierId{static_cast<std::int64_t>(index)},
                          tiers_[index]};
        return promoter.PromoteIdleGroups(cutoffs[index]);
      });
  if (!promoted) {
    return false;
  }

  // Rows that stayed loose before this pass trained a dictionary can shrink
  // now, and the next pass is skipped if nothing is written until then.
  return pass.Dictionary.Trained() == trained ||
         inline_packer.PackIdleGroups(cutoffs.front());
}

}  // namespace smolqlite::pack
