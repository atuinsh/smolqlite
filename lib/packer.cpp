#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "algos.hpp"
#include "chunk.hpp"
#include "chunk_cache.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "tables/chunks.hpp"
#include "tables/merged.hpp"

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {

namespace {

constexpr std::int64_t kFirstTier = 0;

constexpr std::int64_t kEveryOrder = std::numeric_limits<std::int64_t>::max();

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

  [[nodiscard]] auto ValueBytes() const noexcept -> std::size_t {
    return bytes_.size();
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

Packer::Packer(tables::Merged merged, tables::Chunks chunks, ChunkCache& cache,
               const Options& options)
    : merged_(std::move(merged)),
      chunks_(chunks),
      cache_(cache),
      chunk_size_bytes_(options.ChunkSizeBytes),
      deadline_(options.Deadline),
      encoding_(options.Encoding),
      zstd_(options.Level) {}

auto Packer::PackIdleGroups(const sqlextpp::AnyValue& counter) -> Pass {
  return std::ranges::all_of(merged_.IdleGroups(counter),
                             std::bind_front(&Packer::PackGroup, this))
             ? Pass::kFinished
             : Pass::kOutOfTime;
}

auto Packer::PackGroup(const tables::Merged::IdleGroup& idle) -> bool {
  const auto& group = idle.Group;
  const auto packed = chunks_.Ranges(group);
  auto rows = merged_.InlineRows(idle);
  auto candidates = rows | std::views::transform(std::bind_front(
                               Candidate::From, std::span{packed}));

  bool rejected = false;
  std::int64_t reached = kEveryOrder;
  const bool finished = std::ranges::all_of(
      Batched(candidates, PendingChunk{chunk_size_bytes_, encoding_}),
      [&](const PendingChunk& pending) -> bool {
        const auto rows = pending.Rows();
        auto chunk = Chunk::Of(rows);
        const auto data = chunk.Encode(zstd_);
        if (data.size() < pending.ValueBytes()) {
          Write(group, rows, std::move(chunk), data);
        } else {
          rejected = true;
        }

        reached = rows.back().Order;
        return std::chrono::steady_clock::now() < deadline_;
      });
  if (rejected) {
    merged_.MarkTried(group, finished ? kEveryOrder : reached);
  }

  return finished;
}

void Packer::Write(const sqlextpp::AnyValue& group,
                   std::span<const Chunk::OrderedRow> rows, Chunk chunk,
                   std::span<const std::byte> data) {
  const tables::Chunks::Range orders = {
      .First = rows.front().Order,
      .Last = rows.back().Order,
  };
  const auto chunk_id = chunks_.Insert({
      .Group = group,
      .Orders = orders,
      .Tier = kFirstTier,
      .Data = data,
  });
  cache_.Remember(chunk_id, std::move(chunk));
  merged_.MarkPacked(group, orders);
}

}  // namespace smolqlite
