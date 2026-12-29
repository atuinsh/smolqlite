#include "reclaimer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <utility>
#include <vector>

#include "column_pass.hpp"
#include "repacker.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tables/sweep.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/owned_value.hpp"

namespace smolqlite::pack {

namespace {

/// What one pass may check, which bounds the work it adds to a large table.
constexpr std::int64_t kSweptChunks = 8;
constexpr std::int64_t kSweptRows = 1024;

}  // namespace

auto Reclaimer::ReclaimDeadRows() -> bool {
  return std::ranges::all_of(pass_.Dead.Groups(),
                             [this](const sqlextpp::AnyValue& group) -> bool {
                               return ReclaimGroup(group);
                             });
}

auto Reclaimer::ReclaimGroup(const sqlextpp::AnyValue& group) -> bool {
  return std::ranges::all_of(pass_.Chunks.DeadSources(group),
                             [&](const tables::Chunks::Source& source) -> bool {
                               RepackerFor(source.Tier).Reclaim(group, source);
                               return !pass_.Expired();
                             });
}

auto Reclaimer::ReclaimLostRows() -> bool {
  struct Suspect {
    std::int64_t ChunkId;
    sqlextpp::OwnedValue Group;
  };

  // No later pass visits an empty table, and counting its rows is cheap.
  const bool empty = pass_.Merged.Empty();
  std::vector<Suspect> suspects;
  std::int64_t position = empty ? 0 : pass_.Sweep.Position();
  std::int64_t chunks = 0;
  std::int64_t rows = 0;
  const auto within_budget = [&](const tables::Merged::Census& census) -> bool {
    if (census.Lost()) {
      suspects.push_back({
          .ChunkId = census.ChunkId,
          .Group = sqlextpp::OwnedValue{census.Group},
      });
    }

    position = census.ChunkId;
    ++chunks;
    rows += census.Packed;
    return empty || (chunks < kSweptChunks && rows < kSweptRows);
  };
  if (std::ranges::all_of(pass_.Merged.CensusAfter(position), within_budget)) {
    position = 0;
  }

  bool changed = false;
  const auto reclaim = [&](const Suspect& suspect) -> bool {
    const auto group = suspect.Group.View();
    const auto sources = pass_.ChunkRewriteQueries().Sources(group);
    const auto source = std::ranges::find(
        sources, suspect.ChunkId,
        [](const tables::Chunks::Source& chunk) -> std::int64_t {
          return chunk.Chunk.Id;
        });
    if (source == sources.end()) {
      return true;
    }

    // A corrupt range also counts too few rows, and those rows are live.
    auto& repacker = RepackerFor(source->Tier);
    if (!repacker.Intact(sources, source->Chunk)) {
      return true;
    }

    changed |= repacker.Reclaim(group, *source);
    return !pass_.Expired();
  };
  const bool finished = std::ranges::all_of(suspects, reclaim);
  // The chunk may have kept loose rows in its range from being packed.
  if (changed) {
    pass_.Merged.ForgetTried();
  }

  // An interrupted pass checks the same chunks again.
  if (finished) {
    pass_.Sweep.MoveTo(position);
  }

  return finished;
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
