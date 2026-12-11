#ifndef SMOLQLITE_PACKER_HPP
#define SMOLQLITE_PACKER_HPP

#include <chrono>
#include <cstddef>
#include <span>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/encoded_text.hpp"
#include "tables/tables.hpp"

namespace smolqlite {

class Packer {
 public:
  struct Options {
    std::size_t ChunkSizeBytes;
    int Level;
    std::chrono::steady_clock::time_point Deadline;
    sqlextpp::TextEncoding Encoding;
  };

  Packer(tables::Merged merged, tables::Chunks chunks, const Options& options);

  void PackIdleGroups(const sqlextpp::AnyValue& counter);

 private:
  [[nodiscard]] auto PackGroup(const sqlextpp::AnyValue& group) -> bool;

  void Write(const sqlextpp::AnyValue& group,
             std::span<const Chunk::OrderedRow> rows);

  tables::Merged merged_;
  tables::Chunks chunks_;
  std::size_t chunk_size_bytes_;
  std::chrono::steady_clock::time_point deadline_;
  sqlextpp::TextEncoding encoding_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_PACKER_HPP
