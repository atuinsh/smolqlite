#include "inline_packer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <vector>

#include "chunk_builder.hpp"
#include "column_pass.hpp"
#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/merged.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/owned_value.hpp"

namespace smolqlite::pack {

namespace {

[[nodiscard]] auto GapAt(std::span<const tables::Chunks::Range> packed,
                         std::int64_t order) -> std::optional<std::ptrdiff_t> {
  const auto next = std::ranges::upper_bound(packed, order, {},
                                             &tables::Chunks::Range::First);
  if (next != packed.begin() && std::prev(next)->Last >= order) {
    return std::nullopt;
  }

  return next - packed.begin();
}

}  // namespace

auto InlinePacker::PackIdleGroups(const tables::Checkpoints::Checkpoint& cutoff)
    -> bool {
  return std::ranges::all_of(pass_.Merged.IdleGroups(cutoff.Counter.View()),
                             [&](const sqlextpp::AnyValue& group) -> bool {
                               return PackGroup(group, cutoff);
                             });
}

auto InlinePacker::PackGroup(const sqlextpp::AnyValue& group,
                             const tables::Checkpoints::Checkpoint& cutoff)
    -> bool {
  const auto packed = pass_.ChunkQueries().Ranges(group);
  auto& merged = pass_.MergedQueries();
  auto candidates =
      merged.InlineRows(group) |
      std::views::transform([&](const tables::Merged::InlineRow& row)
                                -> std::optional<ChunkBuilder::Row> {
        const auto gap = GapAt(packed, row.Order);
        if (!gap || !row.Bytes) {
          return std::nullopt;
        }
        return ChunkBuilder::Row{
            .Data =
                {
                    .Order = row.Order,
                    .Value = Chunk::Row{row.Type, *row.Bytes, pass_.Encoding},
                },
            .IdleSince = cutoff.Time,
            .Gap = *gap,
        };
      });

  return std::ranges::all_of(Batched(candidates, writer_.NewChunk()),
                             [&](const ChunkBuilder& chunk) -> bool {
                               writer_.Write(group, chunk);
                               merged.MarkPacked(group, chunk.Orders());
                               pass_.DeadQueries().Forget(group,
                                                          chunk.Orders());
                               return !pass_.Expired();
                             });
}

}  // namespace smolqlite::pack
