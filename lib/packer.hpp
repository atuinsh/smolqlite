#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>

#include "chunk.hpp"
#include "encode_queue.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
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
  [[nodiscard]] auto PackGroup(const sqlextpp::OwnedValue& group) -> bool;

  [[nodiscard]] auto Submit(PendingChunk chunk) -> bool;

  [[nodiscard]] auto WriteOldest() -> bool;

  tables::Merged merged_;
  tables::Chunks chunks_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  EncodeQueue queue_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
