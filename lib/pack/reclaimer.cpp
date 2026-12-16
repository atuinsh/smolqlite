#include "reclaimer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "chunk_builder.hpp"
#include "column_pass.hpp"
#include "repacker.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"

namespace smolqlite::pack {

auto Reclaimer::ReclaimDeadRows() -> bool {
  return std::ranges::all_of(pass_.Dead.Groups(),
                             std::bind_front(&Reclaimer::ReclaimGroup, this));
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
  // The stored tier is data. Keep a damaged one from indexing past the config.
  const auto last = static_cast<std::int64_t>(tiers_.size()) - 1;
  const TierId known{std::clamp(tier.Value, std::int64_t{0}, last)};
  return repackers_
      .try_emplace(known, pass_, known,
                   tiers_[static_cast<std::size_t>(known.Value)])
      .first->second;
}

}  // namespace smolqlite::pack
