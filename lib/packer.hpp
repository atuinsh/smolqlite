#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "tables/tables.hpp"

namespace smolqlite {

class Packer {
 public:
  struct Options {
    std::int64_t Tier;
    std::size_t ChunkSizeBytes;
    int Level;
    std::chrono::steady_clock::time_point Deadline;
  };

  Packer(tables::Merged merged, tables::Chunks chunks, tables::Dead dead,
         const Options& options);

  using Idle = tables::Merged::Idle;
  using Time = std::chrono::sys_time<std::chrono::milliseconds>;

  void PackIdleGroups(const Idle& idle);

  void PromoteIdleGroups(const Idle& idle);

 private:
  [[nodiscard]] auto PackGroup(const sqlextpp::AnyValue& group, Time idleSince)
      -> bool;

  [[nodiscard]] auto PromoteGroup(const sqlextpp::AnyValue& group,
                                  Time idleSince) -> bool;

  void Write(const sqlextpp::AnyValue& group, Time idleSince,
             std::span<const Chunk::OrderedRow> rows);

  tables::Merged merged_;
  tables::Chunks chunks_;
  tables::Dead dead_;
  std::int64_t tier_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
