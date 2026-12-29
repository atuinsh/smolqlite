#include "promoter.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ranges>
#include <span>
#include <vector>

#include "column_pass.hpp"
#include "repacker.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

auto Promoter::PromoteIdleGroups(const tables::Checkpoints::Checkpoint& cutoff)
    -> bool {
  // An equality on tier lets SQLite seek by idle_since_ms in each tier.
  const auto promote = [this](const sqlextpp::AnyValue& group) -> bool {
    return PromoteGroup(group);
  };
  const auto sources = std::views::iota(std::int64_t{0}, target_.Value);
  return std::ranges::all_of(sources, [&](std::int64_t source) -> bool {
    return std::ranges::all_of(
        pass_.Merged.IdleGroupsInTier(TierId{source}, cutoff), promote);
  });
}

auto Promoter::PromoteGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto sources = pass_.ChunkRewriteQueries().Sources(group);
  Repacker::ValidateRanges(sources);

  auto pending = repacker_.NewChunk();
  std::ptrdiff_t gap = 0;
  const auto promote = [&](const tables::Chunks::Source& source) -> bool {
    // A retained chunk separates two gaps, even if both sides fit together.
    if (source.Tier >= target_) {
      ++gap;
      return true;
    }

    repacker_.Repack(group, source, gap, pending);
    return !pass_.Expired();
  };
  const bool finished = std::ranges::all_of(sources, promote);

  // A source chunk is the unit of progress. Commit all its surviving rows
  // even when the deadline cuts this group short.
  repacker_.Flush(group, pending);
  return finished && !pass_.Expired();
}

}  // namespace smolqlite::pack
