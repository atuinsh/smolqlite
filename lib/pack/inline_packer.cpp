#include "inline_packer.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite::pack {

namespace {

constexpr std::int64_t kFirstTier = 0;

[[nodiscard]] auto GapAt(std::span<const tables::Chunks::Range> packed,
                         std::int64_t order) -> std::optional<std::ptrdiff_t> {
  const auto next = std::ranges::upper_bound(packed, order, {},
                                             &tables::Chunks::Range::First);
  if (next != packed.begin() && std::prev(next)->Last >= order) {
    return std::nullopt;
  }

  return next - packed.begin();
}

struct Candidate {
  std::int64_t Order;
  std::ptrdiff_t Gap;
  sqlextpp::StorageClass Type;
  std::span<const std::byte> Bytes;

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

InlinePacker::InlinePacker(tables::Merged merged, tables::Chunks chunks,
                           tables::Dead dead, ChunkCache& cache,
                           const Tier& tier, sqlextpp::TextEncoding encoding,
                           std::chrono::steady_clock::time_point deadline)
    : merged_(std::move(merged)),
      chunks_(chunks),
      dead_(dead),
      cache_(cache),
      chunk_size_bytes_(tier.ChunkSizeBytes()),
      deadline_(deadline),
      encoding_(encoding),
      zstd_(tier.Level()) {}

auto InlinePacker::PackIdleGroups(const sqlextpp::AnyValue& counter) -> Pass {
  return std::ranges::all_of(merged_.IdleGroups(counter),
                             std::bind_front(&InlinePacker::PackGroup, this))
             ? Pass::kFinished
             : Pass::kOutOfTime;
}

auto InlinePacker::PackGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto packed = chunks_.Ranges(group);
  auto rows = merged_.InlineRows(group);
  auto candidates = rows | std::views::transform(std::bind_front(
                               Candidate::From, std::span{packed}));

  return std::ranges::all_of(
      Batched(candidates, PendingChunk{chunk_size_bytes_, encoding_}),
      [&](const PendingChunk& chunk) -> bool {
        Write(group, chunk.Rows());
        return std::chrono::steady_clock::now() < deadline_;
      });
}

void InlinePacker::Write(const sqlextpp::AnyValue& group,
                         std::span<const Chunk::OrderedRow> rows) {
  const tables::Chunks::Range orders = {
      .First = rows.front().Order,
      .Last = rows.back().Order,
  };
  auto chunk = Chunk::Of(rows);
  const auto chunk_id = chunks_.Insert({
      .Group = group,
      .Orders = orders,
      .Tier = kFirstTier,
      .Data = chunk.Encode(zstd_),
  });
  cache_.Remember(chunk_id, std::move(chunk));
  merged_.MarkPacked(group, orders);
  dead_.Forget(group, orders);
}

}  // namespace smolqlite::pack
