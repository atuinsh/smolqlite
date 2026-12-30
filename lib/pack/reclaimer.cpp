#include "reclaimer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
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

  // Every chunk is garbage, and no later pass visits an empty table.
  if (pass_.Merged.Empty()) {
    pass_.Chunks.Clear();
    return true;
  }

  auto round = pass_.Sweep.Current();
  if (round == tables::Sweep::Round{}) {
    round.Through = pass_.Chunks.NewestId();
  }
  const auto through = round.Through;

  std::vector<Suspect> suspects;
  std::int64_t chunks = 0;
  std::int64_t rows = 0;
  const auto within_budget = [&](const tables::Merged::Census& census) -> bool {
    if (census.Lost()) {
      suspects.push_back({
          .ChunkId = census.ChunkId,
          .Group = sqlextpp::OwnedValue{census.Group},
      });
    }

    round.After = census.ChunkId;
    ++chunks;
    rows += census.Packed;
    return chunks < kSweptChunks && rows < kSweptRows && !pass_.Expired();
  };
  if (std::ranges::all_of(pass_.Merged.CensusOf(round), within_budget)) {
    round = {};
  }

  bool changed = false;
  const auto reclaim = [&](const Suspect& suspect) -> void {
    const auto group = suspect.Group.View();
    const auto sources = pass_.ChunkRewriteQueries().Sources(group);
    const auto source = std::ranges::find(
        sources, suspect.ChunkId,
        [](const tables::Chunks::Source& chunk) -> std::int64_t {
          return chunk.Chunk.Id;
        });
    // A corrupt range also counts too few rows, and those rows are live.
    if (source == sources.end() ||
        !RepackerFor(source->Tier).Intact(sources, source->Chunk)) {
      return;
    }

    changed |= RepackerFor(source->Tier).Reclaim(group, *source);
  };

  const auto last =
      std::ranges::find_if(suspects, [&](const Suspect& suspect) -> bool {
        reclaim(suspect);
        return pass_.Expired();
      });
  const bool finished =
      last == suspects.end() || std::next(last) == suspects.end();
  // The chunk may have kept loose rows in its range from being packed.
  if (changed) {
    pass_.Merged.ForgetTried();
  }

  // A chunk that holds x'' values stays a suspect, so the next pass must not
  // start with the same chunks again.
  if (!finished) {
    round = {.After = last->ChunkId, .Through = through};
  }
  pass_.Sweep.Save(round);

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
