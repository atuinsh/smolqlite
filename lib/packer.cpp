#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "tables/tables.hpp"

namespace smolqlite {

namespace {

constexpr std::int64_t kFirstTier = 0;

[[nodiscard]] auto Packable(const sqlextpp::AnyValue& value)
    -> std::optional<Chunk::Row> {
  const auto row = std::visit(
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
  if (!row ||
      Chunk::DecodedBytes(1, row->Bytes().size()) > Chunk::kMaxDecodedBytes) {
    return std::nullopt;
  }

  return row;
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
  auto gap = packed.begin();
  PendingChunk pending;

  for (const auto& [order, value] : merged_.InlineRows(group)) {
    const auto next = std::ranges::upper_bound(packed, order, {},
                                               &tables::Chunks::Range::First);
    if (next != packed.begin() && std::prev(next)->Last >= order) {
      continue;
    }

    const auto row = value.and_then(Packable);
    const bool joins = row && next == gap &&
                       (pending.Empty() ||
                        pending.DecodedBytesWith(*row) <= chunk_size_bytes_);
    if (!joins && !Flush(group, pending)) {
      return false;
    }

    gap = next;
    if (row) {
      pending.Append(order, *row);
    }
  }

  return Flush(group, pending);
}

auto Packer::Flush(const sqlextpp::AnyValue& group, PendingChunk& pending)
    -> bool {
  if (pending.Empty()) {
    return true;
  }

  const auto rows = pending.Rows();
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
  pending.Clear();
  return std::chrono::steady_clock::now() < deadline_;
}

auto Packer::PendingChunk::DecodedBytesWith(const Chunk::Row& row) const
    -> std::size_t {
  return Chunk::DecodedBytes(rows_.size() + 1,
                             bytes_.size() + row.Bytes().size());
}

auto Packer::PendingChunk::Rows() const -> std::vector<Chunk::OrderedRow> {
  return rows_ |
         std::views::transform([this](const Row& row) -> Chunk::OrderedRow {
           return {
               .Order = row.Order,
               .Value = Chunk::Row{row.Type, std::span{bytes_}.subspan(
                                                 row.Offset, row.Size)},
           };
         }) |
         std::ranges::to<std::vector>();
}

void Packer::PendingChunk::Append(std::int64_t order, const Chunk::Row& row) {
  const auto bytes = row.Bytes();
  rows_.push_back({
      .Order = order,
      .Type = row.Class(),
      .Offset = bytes_.size(),
      .Size = bytes.size(),
  });
  bytes_.append_range(bytes);
}

void Packer::PendingChunk::Clear() noexcept {
  rows_.clear();
  bytes_.clear();
}

}  // namespace smolqlite
