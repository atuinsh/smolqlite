#include "reclaimer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <utility>

#include "column_pass.hpp"
#include "repacker.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

auto Reclaimer::ReclaimDeadRows() -> bool {
  return std::ranges::all_of(pass_.Dead.Groups(),
                             [this](const sqlextpp::AnyValue& group) -> bool {
                               return ReclaimGroup(group);
                             });
}

auto Reclaimer::ReclaimGroup(const sqlextpp::AnyValue& group) -> bool {
  return std::ranges::all_of(pass_.Chunks.DeadSources(group),
                             [&](const tables::Chunks::Source& source) -> bool {
                               auto& repacker = RepackerFor(source.Tier);
                               auto pending = repacker.NewChunk();
                               repacker.Repack(group, source, 0, pending);
                               repacker.Flush(group, pending);
                               return !pass_.Expired();
                             });
}

auto Reclaimer::RepackerFor(TierId tier) -> Repacker& {
  const auto last = static_cast<std::int64_t>(tiers_.size()) - 1;
  const TierId known{std::clamp(tier.Value, std::int64_t{0}, last)};
  if (const auto found = repackers_.find(known); found != repackers_.end()) {
    return found->second;
  }

  const Tier& target = tiers_[static_cast<std::size_t>(known.Value)];
  return repackers_.emplace(known, Repacker{pass_, known, target})
      .first->second;
}

}  // namespace smolqlite::pack
