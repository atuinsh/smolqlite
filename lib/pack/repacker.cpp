#include "repacker.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "chunk_builder.hpp"
#include "column_pass.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/ranges.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace smolqlite::pack {

Repacker::Repacker(ColumnPass& pass, TierId target, const Tier& tier)
    : pass_(pass),
      writer_(pass, target, tier),
      decoder_(pass.Chunks.Decoder()) {}

void Repacker::ValidateRanges(std::span<const tables::Chunks::Source> sources) {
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
    throw CorruptChunk{fmt::format("a group's chunk ranges overlap at order {}",
                                   overlap[1].First)};
  }
}

auto Repacker::Intact(std::span<const tables::Chunks::Source> sources,
                      const tables::Chunks::Extent& extent) -> bool {
  try {
    ValidateRanges(sources);
    static_cast<void>(Decode(extent));
    return true;
  } catch (const CorruptChunk&) {
    return false;
  } catch (const OversizedChunk&) {
    return false;
  }
}

void Repacker::Repack(const sqlextpp::AnyValue& group,
                      const tables::Chunks::Source& source, std::ptrdiff_t gap,
                      ChunkBuilder& pending) {
  const auto live = LiveOrders(group, source.Chunk.Orders);
  if (live.empty()) {
    pass_.Retire(group, source);
    return;
  }

  Rewrite(group, source, Decode(source.Chunk), live, gap, pending);
}

auto Repacker::Reclaim(const sqlextpp::AnyValue& group,
                       const tables::Chunks::Source& source) -> bool {
  const auto live = LiveOrders(group, source.Chunk.Orders);
  if (live.empty()) {
    pass_.Retire(group, source);
    return true;
  }

  const auto chunk = Decode(source.Chunk);
  const auto orders =
      chunk.Rows() |
      std::views::transform([](const Chunk::OrderedRow& row) -> std::int64_t {
        return row.Order;
      });
  if (std::ranges::includes(live, orders)) {
    pass_.DeadQueries().Forget(group, source.Chunk.Orders);
    return false;
  }

  auto pending = NewChunk();
  Rewrite(group, source, chunk, live, 0, pending);
  Flush(group, pending);
  return true;
}

auto Repacker::LiveOrders(const sqlextpp::AnyValue& group,
                          tables::Chunks::Range orders)
    -> std::vector<std::int64_t> {
  return pass_.MergedRewriteQueries().PackedOrders(group, orders) |
         sqlextpp::ToVector{};
}

auto Repacker::Decode(const tables::Chunks::Extent& extent) -> Chunk {
  auto chunk = pass_.ChunkRewriteQueries().Decode(extent.Id, decoder_);
  const auto rows = chunk.Rows();
  if (rows.front().Order != extent.Orders.First ||
      rows.back().Order != extent.Orders.Last) {
    throw CorruptChunk{
        fmt::format("chunk {} does not match its order range", extent.Id)};
  }

  return chunk;
}

void Repacker::Rewrite(const sqlextpp::AnyValue& group,
                       const tables::Chunks::Source& source, const Chunk& chunk,
                       std::span<const std::int64_t> live, std::ptrdiff_t gap,
                       ChunkBuilder& pending) {
  pass_.Retire(group, source);

  auto next = live.begin();
  std::ranges::for_each(
      chunk.Rows(), [&](const Chunk::OrderedRow& row) -> void {
        next = std::ranges::find_if(
            next, live.end(),
            [&row](std::int64_t order) -> bool { return order >= row.Order; });
        if (next == live.end() || *next != row.Order) {
          return;
        }
        ++next;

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

void Repacker::Flush(const sqlextpp::AnyValue& group,
                     const ChunkBuilder& pending) {
  if (!pending.Empty()) {
    writer_.Write(group, pending);
  }
}

}  // namespace smolqlite::pack
