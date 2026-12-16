#include "promoter.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "chunk_builder.hpp"
#include "column_pass.hpp"
#include "repacker.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"

namespace smolqlite::pack {

namespace {

void ValidateRanges(std::span<const tables::Chunks::Source> sources) {
  const auto orders = sources |
                      std::views::transform(&tables::Chunks::Source::Chunk) |
                      std::views::transform(&tables::Chunks::Extent::Orders);
  if (std::ranges::any_of(orders, [](tables::Chunks::Range range) -> bool {
        return range.First > range.Last;
      })) {
    throw CorruptChunk{"a chunk's order range is reversed"};
  }

  const auto overlaps = [](tables::Chunks::Range left,
                           tables::Chunks::Range right) -> bool {
    return left.Last >= right.First;
  };
  if (const auto overlap = std::ranges::adjacent_find(orders, overlaps);
      overlap != orders.end()) {
    throw CorruptChunk{std::format("a group's chunk ranges overlap at order {}",
                                   overlap[1].First)};
  }
}

}  // namespace

auto Promoter::PromoteIdleGroups(const tables::Checkpoints::Checkpoint& cutoff)
    -> bool {
  // An equality on tier lets SQLite seek by idle_since_ms in each tier.
  const auto promote = std::bind_front(&Promoter::PromoteGroup, this);
  const auto sources = std::views::iota(std::int64_t{0}, target_.Value);
  return std::ranges::all_of(sources, [&](std::int64_t source) -> bool {
    return std::ranges::all_of(
        pass_.Merged.IdleGroupsInTier(TierId{source}, cutoff), promote);
  });
}

auto Promoter::PromoteGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto sources = pass_.Chunks.Sources(group);
  ValidateRanges(sources);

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
