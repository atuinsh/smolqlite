#include "encode_queue.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <ranges>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/owned_value.hpp"

namespace smolqlite {

PendingChunk::PendingChunk(sqlextpp::OwnedValue group)
    : group_(std::move(group)) {}

auto PendingChunk::DecodedBytes() const -> std::size_t {
  return Chunk::DecodedBytes(rows_.size(), bytes_.size());
}

auto PendingChunk::DecodedBytesWith(const Chunk::Row& row) const
    -> std::size_t {
  return Chunk::DecodedBytes(rows_.size() + 1,
                             bytes_.size() + row.Bytes().size());
}

void PendingChunk::Append(std::int64_t order, const Chunk::Row& row) {
  const auto bytes = row.Bytes();
  rows_.push_back({
      .Order = order,
      .Type = row.Class(),
      .Offset = bytes_.size(),
      .Size = bytes.size(),
  });
  bytes_.append_range(bytes);
}

auto PendingChunk::Encode(ZstdCompressor& compressor) && -> EncodedChunk {
  const auto rows =
      rows_ |
      std::views::transform([this](const Row& row) -> Chunk::OrderedRow {
        return {
            .Order = row.Order,
            .Value = Chunk::Row{row.Type, std::span{bytes_}.subspan(row.Offset,
                                                                    row.Size)},
        };
      }) |
      std::ranges::to<std::vector>();

  return {
      .Group = std::move(group_),
      .Orders = {.First = rows.front().Order, .Last = rows.back().Order},
      .Data = Chunk::Encode(rows, compressor),
  };
}

EncodeQueue::EncodeQueue(int level)
    : level_(level),
      max_jobs_(std::max(std::size_t{std::thread::hardware_concurrency()},
                         std::size_t{1})) {}

void EncodeQueue::Push(PendingChunk chunk) {
  const std::size_t decoded_bytes = chunk.DecodedBytes();
  jobs_.push_back({
      .DecodedBytes = decoded_bytes,
      .Encoding = std::async(std::launch::async | std::launch::deferred,
                             [chunk = std::move(chunk),
                              compressor = TakeCompressor()] mutable -> Result {
                               auto encoded =
                                   std::move(chunk).Encode(compressor);
                               return {
                                   .Encoded = std::move(encoded),
                                   .Compressor = std::move(compressor),
                               };
                             }),
  });
  queued_bytes_ += decoded_bytes;
}

auto EncodeQueue::Pop() -> EncodedChunk {
  auto job = std::move(jobs_.front());
  jobs_.pop_front();
  queued_bytes_ -= job.DecodedBytes;

  auto [encoded, compressor] = job.Encoding.get();
  compressors_.push_back(std::move(compressor));
  return std::move(encoded);
}

auto EncodeQueue::IsFull() const noexcept -> bool {
  return jobs_.size() >= max_jobs_ || queued_bytes_ >= kMaxQueuedBytes;
}

auto EncodeQueue::IsOldestReady() const -> bool {
  return !jobs_.empty() &&
         jobs_.front().Encoding.wait_for(std::chrono::seconds{0}) ==
             std::future_status::ready;
}

auto EncodeQueue::TakeCompressor() -> ZstdCompressor {
  if (compressors_.empty()) {
    return ZstdCompressor{level_};
  }

  auto compressor = std::move(compressors_.back());
  compressors_.pop_back();
  return compressor;
}

}  // namespace smolqlite
