#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "algos.hpp"
#include "chunk.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "tables/tables.hpp"

namespace smolqlite {

namespace {

constexpr std::int64_t kFirstTier = 0;

struct Candidate {
  std::int64_t Order;
  std::ptrdiff_t Gap;
  Chunk::Row Value;
};

class PendingChunk {
 public:
  [[nodiscard]] explicit PendingChunk(std::size_t targetBytes)
      : target_bytes_(targetBytes) {}

  [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

  [[nodiscard]] auto Accepts(const Candidate& row) const -> bool {
    const std::size_t size = Chunk::DecodedBytes(
        rows_.size() + 1, bytes_.size() + row.Value.Bytes().size());
    return Empty() ? size <= Chunk::kMaxDecodedBytes
                   : row.Gap == gap_ && size <= target_bytes_;
  }

  void Append(const Candidate& row) {
    const auto bytes = row.Value.Bytes();
    gap_ = row.Gap;
    rows_.push_back({
        .Order = row.Order,
        .Type = row.Value.Class(),
        .Offset = bytes_.size(),
        .Size = bytes.size(),
    });
    bytes_.append_range(bytes);
  }

  [[nodiscard]] auto Rows() const -> std::vector<Chunk::OrderedRow> {
    return rows_ |
           std::views::transform([this](const Slot& row) -> Chunk::OrderedRow {
             return {
                 .Order = row.Order,
                 .Value = Chunk::Row{row.Type, std::span{bytes_}.subspan(
                                                   row.Offset, row.Size)},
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
  std::ptrdiff_t gap_ = 0;
  std::vector<Slot> rows_;
  std::vector<std::byte> bytes_;
};

[[nodiscard]] auto GapAt(std::span<const tables::Chunks::Range> packed,
                         std::int64_t order) -> std::optional<std::ptrdiff_t> {
  const auto next = std::ranges::upper_bound(packed, order, {},
                                             &tables::Chunks::Range::First);
  if (next != packed.begin() && std::prev(next)->Last >= order) {
    return std::nullopt;
  }

  return next - packed.begin();
}

[[nodiscard]] auto ChunkRow(const sqlextpp::AnyValue& value)
    -> std::optional<Chunk::Row> {
  return std::visit(
      Overloaded{
          [](std::string_view text) -> std::optional<Chunk::Row> {
            return text;
          },
          [](std::span<const std::byte> blob) -> std::optional<Chunk::Row> {
            return blob;
          },
          [](std::int64_t) -> std::optional<Chunk::Row> {
            return std::nullopt;
          },
          [](double) -> std::optional<Chunk::Row> { return std::nullopt; },
      },
      value);
}

[[nodiscard]] auto CandidateFrom(std::span<const tables::Chunks::Range> packed,
                                 const tables::Merged::InlineRow& row)
    -> std::optional<Candidate> {
  const auto gap = GapAt(packed, row.Order);
  const auto value = row.Value.and_then(ChunkRow);
  if (!gap || !value) {
    return std::nullopt;
  }

  return Candidate{.Order = row.Order, .Gap = *gap, .Value = *value};
}

}  // namespace

Packer::Packer(tables::Merged merged, tables::Chunks chunks,
               const Options& options)
    : merged_(std::move(merged)),
      chunks_(chunks),
      chunk_size_bytes_(options.ChunkSizeBytes),
      deadline_(options.Deadline),
      zstd_(options.Level) {}

void Packer::PackIdleGroups(const sqlextpp::AnyValue& counter) {
  for (const auto& group : merged_.IdleGroups(counter)) {
    if (!PackGroup(group)) {
      return;
    }
  }
}

auto Packer::PackGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto packed = chunks_.Ranges(group);
  auto rows = merged_.InlineRows(group);
  auto candidates = rows | std::views::transform(std::bind_front(
                               CandidateFrom, std::span{packed}));

  return std::ranges::all_of(
      Batched(candidates, PendingChunk{chunk_size_bytes_}),
      [&](const PendingChunk& chunk) -> bool {
        Write(group, chunk.Rows());
        return std::chrono::steady_clock::now() < deadline_;
      });
}

void Packer::Write(const sqlextpp::AnyValue& group,
                   std::span<const Chunk::OrderedRow> rows) {
  const tables::Chunks::Range orders = {
      .First = rows.front().Order,
      .Last = rows.back().Order,
  };
  chunks_.Insert({
      .Group = group,
      .Orders = orders,
      .Tier = kFirstTier,
      .Data = Chunk::Encode(rows, zstd_),
  });
  merged_.MarkPacked(group, orders);
}

}  // namespace smolqlite
