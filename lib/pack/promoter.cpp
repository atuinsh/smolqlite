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
#include "column_dictionary.hpp"
#include "column_pass.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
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

Promoter::Promoter(ColumnPass& pass, TierId target, const Tier& tier)
    : pass_(pass),
      target_(target),
      writer_(pass, target, tier),
      decoder_(pass.Chunks.Decoder()) {}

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

  auto pending = writer_.NewChunk();
  std::ptrdiff_t gap = 0;
  const auto promote = [&](const tables::Chunks::Source& source) -> bool {
    // A retained chunk separates two gaps, even if both sides fit together.
    if (source.Tier >= target_) {
      ++gap;
      return true;
    }

    RepackSource(group, source, gap, pending);
    pass_.Dead.Forget(group, source.Chunk.Orders);
    return !pass_.Expired();
  };
  const bool finished = std::ranges::all_of(sources, promote);

  // A source chunk is the unit of progress. Commit all its surviving rows
  // even when the deadline cuts this group short.
  if (!pending.Empty()) {
    writer_.Write(group, pending);
  }
  return finished && !pass_.Expired();
}

void Promoter::RepackSource(const sqlextpp::AnyValue& group,
                            const tables::Chunks::Source& source,
                            std::ptrdiff_t gap, ChunkBuilder& pending) {
  const auto& [id, orders] = source.Chunk;
  const auto chunk = pass_.Chunks.Decode(id, decoder_);
  const auto rows = chunk.Rows();
  if (rows.front().Order != orders.First || rows.back().Order != orders.Last) {
    throw CorruptChunk{
        std::format("chunk {} does not match its order range", id)};
  }

  // The decoded chunk owns its rows. Retire the source before any flush
  // so training never counts both the original bytes and their replacement.
  pass_.Chunks.Delete(id);
  pass_.Dictionary.Removed(source.StoredBytes);

  // The user table is authoritative. Walk both ordered streams once, including
  // across holes where a real empty blob happens to look like a marker.
  auto packed = pass_.Merged.PackedOrders(group, orders);
  auto live = packed.begin();
  std::ranges::for_each(rows, [&](const Chunk::OrderedRow& row) -> void {
    live = std::ranges::find_if(
        live, packed.end(),
        std::bind_back(std::ranges::greater_equal{}, row.Order));
    if (live == packed.end() || *live != row.Order) {
      return;
    }
    ++live;

    const ChunkBuilder::Row candidate{
        .Data = row,
        .IdleSince = source.IdleSince,
        .Gap = gap,
    };
    if (!pending.Accepts(candidate)) {
      writer_.Write(group, pending);
      pending = writer_.NewChunk();
    }
    pending.Append(candidate);
  });
}

}  // namespace smolqlite::pack
