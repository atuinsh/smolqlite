#include "promoter.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "chunk_builder.hpp"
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

auto Promoter::PromoteIdleGroups(const tables::Checkpoints::Checkpoint& cutoff)
    -> bool {
  // An equality on tier lets SQLite seek by idle_since_ms in each tier.
  for (const auto source : std::views::iota(std::int64_t{0}, target_.Value)) {
    for (const auto& group :
         pass_.Merged.IdleGroupsInTier(TierId{source}, cutoff)) {
      if (!PromoteGroup(group)) {
        return false;
      }
    }
  }
  return true;
}

auto Promoter::PromoteGroup(const sqlextpp::AnyValue& group) -> bool {
  // Snapshot the ranges before replacing any of them. A retained chunk
  // separates two gaps, even when both sides fit in one output chunk.
  const auto sources = pass_.Chunks.Sources(group);
  std::optional<std::int64_t> last;
  for (const auto& source : sources) {
    const auto& orders = source.Chunk.Orders;
    if (orders.First > orders.Last) {
      throw CorruptChunk{"a chunk's order range is reversed"};
    }
    if (last && *last >= orders.First) {
      throw CorruptChunk{std::format(
          "a group's chunk ranges overlap at order {}", orders.First)};
    }
    last = orders.Last;
  }

  auto pending = writer_.NewChunk();
  std::ptrdiff_t gap = 0;
  for (const auto& source : sources) {
    if (source.Tier >= target_) {
      ++gap;
      continue;
    }

    CopyLiveRows(group, source, gap, pending);
    pass_.Chunks.Delete(source.Chunk.Id);
    pass_.Dead.Forget(group, source.Chunk.Orders);
    if (pass_.Expired()) {
      break;
    }
  }

  // A source chunk is the unit of progress. Commit all its surviving rows
  // even when the deadline cuts this group short.
  if (!pending.Empty()) {
    writer_.Write(group, pending);
  }
  return !pass_.Expired();
}

void Promoter::CopyLiveRows(const sqlextpp::AnyValue& group,
                            const tables::Chunks::Source& source,
                            std::ptrdiff_t gap, ChunkBuilder& pending) {
  const auto& [id, orders] = source.Chunk;
  const auto chunk = pass_.Chunks.Decode(id, decoder_);
  const auto rows = chunk.Rows();
  if (rows.front().Order != orders.First || rows.back().Order != orders.Last) {
    throw CorruptChunk{
        std::format("chunk {} does not match its order range", id)};
  }

  // The user table is authoritative. Walk both ordered streams once, including
  // across holes where a real empty blob happens to look like a marker.
  auto packed = pass_.Merged.PackedOrders(group, orders);
  auto live = packed.begin();
  for (const auto& row : rows) {
    while (live != packed.end() && *live < row.Order) {
      ++live;
    }
    if (live == packed.end() || *live != row.Order) {
      continue;
    }

    const ChunkBuilder::Row candidate{
        .Order = row.Order,
        .Type = row.Value.Class(),
        .Bytes = row.Value.Bytes(),
        .IdleSince = source.IdleSince,
        .Gap = gap,
    };
    if (!pending.Accepts(candidate)) {
      writer_.Write(group, pending);
      pending = writer_.NewChunk();
    }
    pending.Append(candidate);
  }
}

}  // namespace smolqlite::pack
