#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

#include "algos.hpp"
#include "chunk.hpp"
#include "encode_queue.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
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
      queue_(options.Level) {}

void Packer::PackIdleGroups(const sqlextpp::AnyValue& counter) {
  for (const auto& group : merged_.IdleGroups(counter)) {
    if (!PackGroup(group)) {
      return;
    }
  }

  while (!queue_.Empty()) {
    if (!WriteOldest()) {
      return;
    }
  }
}

auto Packer::PackGroup(const sqlextpp::OwnedValue& group) -> bool {
  const auto packed = chunks_.Ranges(group.View());
  auto gap = packed.begin();
  PendingChunk pending{group};

  for (const auto& [order, value] : merged_.InlineRows(group.View())) {
    const auto next = std::ranges::upper_bound(packed, order, {},
                                               &tables::Chunks::Range::First);
    if (next != packed.begin() && std::prev(next)->Last >= order) {
      continue;
    }

    const auto row = value.and_then(Packable);
    const bool joins = row && next == gap &&
                       (pending.Empty() ||
                        pending.DecodedBytesWith(*row) <= chunk_size_bytes_);
    if (!joins && !Submit(std::exchange(pending, PendingChunk{group}))) {
      return false;
    }

    gap = next;
    if (row) {
      pending.Append(order, *row);
    }
  }

  return Submit(std::move(pending));
}

auto Packer::Submit(PendingChunk chunk) -> bool {
  if (chunk.Empty()) {
    return true;
  }

  queue_.Push(std::move(chunk));
  while (queue_.IsFull() || queue_.IsOldestReady()) {
    if (!WriteOldest()) {
      return false;
    }
  }

  return true;
}

auto Packer::WriteOldest() -> bool {
  const auto chunk = queue_.Pop();
  const auto group = chunk.Group.View();
  chunks_.Insert({
      .Group = group,
      .Orders = chunk.Orders,
      .Tier = kFirstTier,
      .Data = chunk.Data,
  });
  merged_.MarkPacked(group, chunk.Orders);
  return std::chrono::steady_clock::now() < deadline_;
}

}  // namespace smolqlite
