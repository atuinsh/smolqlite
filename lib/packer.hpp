#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "tables/tables.hpp"

namespace smolqlite {

class Packer {
 public:
  struct Options {
    std::size_t ChunkSizeBytes;
    int Level;
    std::chrono::steady_clock::time_point Deadline;
  };

  Packer(tables::Merged merged, tables::Chunks chunks, const Options& options);

  void PackIdleGroups(const sqlextpp::AnyValue& counter);

 private:
  class PendingChunk {
   public:
    [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

    [[nodiscard]] auto DecodedBytesWith(const Chunk::Row& row) const
        -> std::size_t;

    [[nodiscard]] auto Rows() const -> std::vector<Chunk::OrderedRow>;

    void Append(std::int64_t order, const Chunk::Row& row);

    void Clear() noexcept;

   private:
    struct Row {
      std::int64_t Order;
      sqlextpp::StorageClass Type;
      std::size_t Offset;
      std::size_t Size;
    };

    std::vector<Row> rows_;
    std::vector<std::byte> bytes_;
  };

  [[nodiscard]] auto PackGroup(const sqlextpp::AnyValue& group) -> bool;

  [[nodiscard]] auto Flush(const sqlextpp::AnyValue& group,
                           PendingChunk& pending) -> bool;

  tables::Merged merged_;
  tables::Chunks chunks_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
