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
#include "column_dictionary.hpp"
#include "column_pass.hpp"
#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/merged.hpp"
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
  return std::ranges::all_of(
      pass_.Merged.IdleGroups(cutoff.Counter.View()),
      [&](const tables::Merged::IdleGroup& idle) -> bool {
        return PackGroup(idle, cutoff);
      });
}

auto InlinePacker::PackGroup(const tables::Merged::IdleGroup& idle,
                             const tables::Checkpoints::Checkpoint& cutoff)
    -> bool {
  const auto& group = idle.Group;
  const auto packed = pass_.ChunkQueries().Ranges(group);
  auto& merged = pass_.MergedQueries();
  auto candidates =
      merged.InlineRows(idle) |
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

  const bool trained = pass_.Dictionary.Trained();
  bool rejected = false;
  std::int64_t reached = tables::Merged::kEveryOrder;
  const bool finished =
      std::ranges::all_of(Batched(candidates, writer_.NewChunk()),
                          [&](const ChunkBuilder& chunk) -> bool {
                            const auto orders = chunk.Orders();
                            if (writer_.WriteIfSmaller(group, chunk)) {
                              merged.MarkPacked(group, orders);
                              pass_.DeadQueries().Forget(group, orders);
                            } else {
                              rejected = true;
                            }

                            reached = orders.Last;
                            return !pass_.Expired();
                          });
  // A dictionary that this group trained can shrink the rows before it.
  if (rejected && pass_.Dictionary.Trained() == trained) {
    merged.MarkTried(group, finished ? tables::Merged::kEveryOrder : reached);
  }

  return finished;
}

}  // namespace smolqlite::pack
