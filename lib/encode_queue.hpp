#ifndef SMOLQLITE_ENCODE_QUEUE_HPP
#define SMOLQLITE_ENCODE_QUEUE_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <future>
#include <vector>

#include "buffer.hpp"
#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "tables/chunks.hpp"

namespace smolqlite {

struct EncodedChunk {
  sqlextpp::OwnedValue Group;
  tables::Chunks::Range Orders;
  ByteBuffer Data;
};

class PendingChunk {
 public:
  explicit PendingChunk(sqlextpp::OwnedValue group);

  [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

  [[nodiscard]] auto DecodedBytes() const -> std::size_t;

  [[nodiscard]] auto DecodedBytesWith(const Chunk::Row& row) const
      -> std::size_t;

  void Append(std::int64_t order, const Chunk::Row& row);

  [[nodiscard]] auto Encode(ZstdCompressor& compressor) && -> EncodedChunk;

 private:
  struct Row {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::size_t Offset;
    std::size_t Size;
  };

  sqlextpp::OwnedValue group_;
  std::vector<Row> rows_;
  std::vector<std::byte> bytes_;
};

class EncodeQueue {
 public:
  explicit EncodeQueue(int level);

  void Push(PendingChunk chunk);

  [[nodiscard]] auto Pop() -> EncodedChunk;

  [[nodiscard]] auto Empty() const noexcept -> bool { return jobs_.empty(); }

  [[nodiscard]] auto IsFull() const noexcept -> bool;

  [[nodiscard]] auto IsOldestReady() const -> bool;

 private:
  static constexpr std::size_t kMaxQueuedBytes = Chunk::kMaxDecodedBytes;

  struct Result {
    EncodedChunk Encoded;
    ZstdCompressor Compressor;
  };

  struct Job {
    std::size_t DecodedBytes;
    std::future<Result> Encoding;
  };

  [[nodiscard]] auto TakeCompressor() -> ZstdCompressor;

  int level_;
  std::size_t max_jobs_;
  std::size_t queued_bytes_ = 0;
  std::vector<ZstdCompressor> compressors_;
  std::deque<Job> jobs_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_ENCODE_QUEUE_HPP
