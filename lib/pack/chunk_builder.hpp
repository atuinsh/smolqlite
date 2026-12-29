#ifndef SMOLQLITE_PACK_CHUNK_BUILDER_HPP
#define SMOLQLITE_PACK_CHUNK_BUILDER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/chunks.hpp"

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite::pack {

/// Own the bytes while SQLite advances its cursor or a source chunk goes away.
class ChunkBuilder {
 public:
  struct Row {
    Chunk::OrderedRow Data;
    std::chrono::sys_time<std::chrono::milliseconds> IdleSince;
    std::ptrdiff_t Gap = 0;
  };

  [[nodiscard]] explicit ChunkBuilder(std::size_t targetBytes)
      : target_bytes_(targetBytes) {}

  [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

  [[nodiscard]] auto Accepts(const Row& row) const -> bool;

  void Append(const Row& row);

  [[nodiscard]] auto Orders() const -> tables::Chunks::Range {
    return {.First = rows_.front().Order, .Last = rows_.back().Order};
  }

  [[nodiscard]] auto ValueBytes() const noexcept -> std::size_t {
    return bytes_.size();
  }

  [[nodiscard]] auto RowCount() const noexcept -> std::int64_t {
    return std::ssize(rows_);
  }

  [[nodiscard]] auto IdleSince() const noexcept { return idle_since_; }

  [[nodiscard]] auto Build() const -> Chunk;

 private:
  struct Slot {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::size_t Offset;
    std::size_t Size;
  };

  std::size_t target_bytes_;
  std::ptrdiff_t gap_ = 0;
  std::chrono::sys_time<std::chrono::milliseconds> idle_since_;
  std::optional<sqlextpp::TextEncoding> encoding_;
  std::vector<Slot> rows_;
  std::vector<std::byte> bytes_;
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_CHUNK_BUILDER_HPP
