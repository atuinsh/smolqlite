#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "algos.hpp"
#include "chunk.hpp"
#include "chunk_cache.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "tables/chunks.hpp"
#include "tables/dead.hpp"
#include "tables/merged.hpp"

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {

namespace {

[[nodiscard]] auto OrdersOf(std::span<const Chunk::OrderedRow> rows)
    -> tables::Chunks::Range {
  return {.First = rows.front().Order, .Last = rows.back().Order};
}

[[nodiscard]] auto GapAt(std::span<const tables::Chunks::Range> packed,
                         std::int64_t order) -> std::optional<std::ptrdiff_t> {
  const auto next = std::ranges::upper_bound(packed, order, {},
                                             &tables::Chunks::Range::First);
  if (next != packed.begin() && std::prev(next)->Last >= order) {
    return std::nullopt;
  }

  return next - packed.begin();
}

struct OverlappingChunks final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit OverlappingChunks(std::int64_t order)
      : sqlextpp::exception::Base(std::format(
            "a group's chunks overlap: order {} is in a chunk being promoted "
            "and inside the range of a chunk already in a higher tier",
            order)) {}
};

struct Candidate {
  std::int64_t Order;
  std::ptrdiff_t Gap;
  sqlextpp::StorageClass Type;
  std::span<const std::byte> Bytes;

  [[nodiscard]] static auto Promoted(
      std::span<const tables::Chunks::Range> kept, const Chunk::OrderedRow& row)
      -> Candidate {
    const auto gap = GapAt(kept, row.Order);
    if (!gap) {
      throw OverlappingChunks{row.Order};
    }

    return {
        .Order = row.Order,
        .Gap = *gap,
        .Type = row.Value.Class(),
        .Bytes = row.Value.Bytes(),
    };
  }

  [[nodiscard]] static auto From(std::span<const tables::Chunks::Range> packed,
                                 const tables::Merged::InlineRow& row)
      -> std::optional<Candidate> {
    const auto gap = GapAt(packed, row.Order);
    if (!gap || !row.Bytes) {
      return std::nullopt;
    }

    return Candidate{
        .Order = row.Order,
        .Gap = *gap,
        .Type = row.Type,
        .Bytes = *row.Bytes,
    };
  }
};

class PendingChunk {
 public:
  [[nodiscard]] PendingChunk(std::size_t targetBytes,
                             sqlextpp::TextEncoding encoding)
      : target_bytes_(targetBytes), encoding_(encoding) {}

  [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

  [[nodiscard]] auto Accepts(const Candidate& row) const -> bool {
    const std::size_t size =
        Chunk::DecodedBytes(rows_.size() + 1, bytes_.size() + row.Bytes.size());
    return Empty() ? size <= Chunk::kMaxDecodedBytes
                   : row.Gap == gap_ && size <= target_bytes_;
  }

  void Append(const Candidate& row) {
    gap_ = row.Gap;
    rows_.push_back({
        .Order = row.Order,
        .Type = row.Type,
        .Offset = bytes_.size(),
        .Size = row.Bytes.size(),
    });
    bytes_.append_range(row.Bytes);
  }

  [[nodiscard]] auto Rows() const -> std::vector<Chunk::OrderedRow> {
    return rows_ |
           std::views::transform([this](const Slot& row) -> Chunk::OrderedRow {
             return {
                 .Order = row.Order,
                 .Value =
                     Chunk::Row{row.Type,
                                std::span{bytes_}.subspan(row.Offset, row.Size),
                                encoding_},
             };
           }) |
           std::ranges::to<std::vector>();
  }

 private:
  struct Slot {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::size_t Offset;
    std::size_t Size;
  };

  std::size_t target_bytes_;
  sqlextpp::TextEncoding encoding_;
  std::ptrdiff_t gap_ = 0;
  std::vector<Slot> rows_;
  std::vector<std::byte> bytes_;
};

}  // namespace

Packer::Packer(tables::Merged merged, tables::Chunks chunks, tables::Dead dead,
               ChunkCache& cache, const Options& options)
    : merged_(std::move(merged)),
      chunks_(chunks),
      dead_(dead),
      cache_(cache),
      tier_(options.Tier),
      chunk_size_bytes_(options.ChunkSizeBytes),
      deadline_(options.Deadline),
      encoding_(options.Encoding),
      zstd_(options.Level) {}

auto Packer::PackIdleGroups(const Idle& idle) -> Pass {
  return std::ranges::all_of(merged_.IdleGroups(idle.Counter),
                             [&](const sqlextpp::AnyValue& group) -> bool {
                               return PackGroup(group, idle.Since);
                             })
             ? Pass::kFinished
             : Pass::kOutOfTime;
}

auto Packer::PackGroup(const sqlextpp::AnyValue& group, Time idleSince)
    -> bool {
  const auto packed = chunks_.Ranges(group);
  auto rows = merged_.InlineRows(group);
  auto candidates = rows | std::views::transform(std::bind_front(
                               Candidate::From, std::span{packed}));

  return std::ranges::all_of(
      Batched(candidates, PendingChunk{chunk_size_bytes_, encoding_}),
      [&](const PendingChunk& chunk) -> bool {
        const auto rows = chunk.Rows();
        const auto orders = OrdersOf(rows);
        Write(group, idleSince, rows);
        merged_.MarkPacked(group, orders);
        dead_.Forget(group, orders);
        return std::chrono::steady_clock::now() < deadline_;
      });
}

auto Packer::PromoteIdleGroups(const Idle& idle) -> Pass {
  for (const auto source : std::views::iota(std::int64_t{0}, tier_)) {
    for (const auto& group : merged_.IdleGroupsInTier(source, idle)) {
      if (!PromoteGroup(group)) {
        return Pass::kOutOfTime;
      }
    }
  }

  return Pass::kFinished;
}

auto Packer::PromoteGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto extents = chunks_.Extents(group);
  const auto below = [this](const tables::Chunks::Extent& extent) -> bool {
    return extent.Tier < tier_;
  };
  const auto idle_since = std::ranges::fold_left(
      extents | std::views::filter(below) |
          std::views::transform(&tables::Chunks::Extent::IdleSince),
      Time::min(),
      [](Time newest, Time since) -> Time { return std::max(newest, since); });
  const auto kept = extents | std::views::filter(std::not_fn(below)) |
                    std::views::transform(&tables::Chunks::Extent::Orders) |
                    std::ranges::to<std::vector>();
  const auto packed = merged_.PackedOrders(group);
  const auto live = [&packed](const Chunk::OrderedRow& row) -> bool {
    return std::ranges::binary_search(packed, row.Order);
  };

  PendingChunk pending{chunk_size_bytes_, encoding_};
  for (const auto& extent : extents | std::views::filter(below)) {
    const auto chunk = chunks_.Decode(extent.Id, zstd_);
    for (const auto& row : chunk.Rows() | std::views::filter(live)) {
      const auto candidate = Candidate::Promoted(kept, row);
      if (!pending.Accepts(candidate)) {
        Write(group, idle_since, pending.Rows());
        pending = PendingChunk{chunk_size_bytes_, encoding_};
      }

      pending.Append(candidate);
    }

    chunks_.Delete(extent.Id);
    dead_.Forget(group, extent.Orders);
    if (std::chrono::steady_clock::now() >= deadline_) {
      break;
    }
  }

  if (!pending.Empty()) {
    Write(group, idle_since, pending.Rows());
  }

  return std::chrono::steady_clock::now() < deadline_;
}

void Packer::Write(const sqlextpp::AnyValue& group, Time idleSince,
                   std::span<const Chunk::OrderedRow> rows) {
  auto chunk = Chunk::Of(rows);
  const auto chunk_id = chunks_.Insert({
      .Group = group,
      .Orders = OrdersOf(rows),
      .Tier = tier_,
      .IdleSince = idleSince,
      .Data = chunk.Encode(zstd_),
  });
  cache_.Remember(chunk_id, std::move(chunk));
}

}  // namespace smolqlite
