#ifndef SMOLQLITE_TABLES_CHUNKS_HPP
#define SMOLQLITE_TABLES_CHUNKS_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "checkpoints.hpp"
#include "config.hpp"
#include "dictionaries.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Chunks {
 public:
  struct Range {
    std::int64_t First;
    std::int64_t Last;
  };

  struct Extent {
    std::int64_t Id;
    Range Orders;
  };

  struct Source {
    Extent Chunk;
    TierId Tier;
    std::chrono::sys_time<std::chrono::milliseconds> IdleSince;
    std::size_t StoredBytes;
  };

  struct Entry {
    sqlextpp::AnyValue Group;
    Range Orders;
    TierId Tier;
    std::chrono::sys_time<std::chrono::milliseconds> IdleSince;
    std::int64_t RowCount;
    std::span<const std::byte> Data;
  };

  Chunks(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, ConfigId configId)
      -> Chunks;

  [[nodiscard]] auto Name() const -> std::string;

  [[nodiscard]] auto Exists() const -> bool;

  [[nodiscard]] auto Empty() const -> bool;

  /// The id of the newest chunk, or 0 without any chunks.
  [[nodiscard]] auto NewestId() const -> std::int64_t;

  void Clear() const;

  void EnsureTiering(const Checkpoints::Checkpoint& first);

  /// Chunks from before row counts keep `NULL`, and so do the chunks that an
  /// older release writes.
  void EnsureRowCounts();

  [[nodiscard]] auto Data(std::int64_t chunkId) const
      -> sqlextpp::Select<std::span<const std::byte>>;

  [[nodiscard]] auto Newest() const
      -> sqlextpp::Select<std::span<const std::byte>>;

  [[nodiscard]] auto StoredBytesUpTo(std::size_t limit) const -> std::size_t;

  [[nodiscard]] auto Decoder() const -> ZstdDecoder<Dictionaries>;

  [[nodiscard]] auto Decode(std::int64_t chunkId,
                            ZstdDecoder<Dictionaries>& decoder) const -> Chunk;

  [[nodiscard]] auto Decode(std::int64_t chunkId,
                            std::span<const std::byte> stored,
                            ZstdDecoder<Dictionaries>& decoder) const -> Chunk;

  [[nodiscard]] auto Extents(const sqlextpp::AnyValue& group) const
      -> std::vector<Extent>;

  [[nodiscard]] auto DeadSources(const sqlextpp::AnyValue& group) const
      -> std::vector<Source>;

  class Writer {
   public:
    explicit Writer(const Chunks& table);

    [[nodiscard]] auto Ranges(const sqlextpp::AnyValue& group)
        -> std::vector<Range>;

    [[nodiscard]] auto Insert(const Entry& entry) -> std::int64_t;

   private:
    sqlextpp::Query ranges_;
    sqlextpp::Query insert_;
  };

  class Rewriter {
   public:
    explicit Rewriter(const Chunks& table);

    [[nodiscard]] auto Sources(const sqlextpp::AnyValue& group)
        -> std::vector<Source>;

    [[nodiscard]] auto Decode(std::int64_t chunkId,
                              ZstdDecoder<Dictionaries>& decoder) -> Chunk;

    void Delete(std::int64_t chunkId);

   private:
    const Chunks& table_;
    sqlextpp::Query sources_;
    sqlextpp::Query data_;
    sqlextpp::Query delete_;
  };

 private:
  [[nodiscard]] auto Decode(std::int64_t chunkId, sqlextpp::Cursor stored,
                            ZstdDecoder<Dictionaries>& decoder) const -> Chunk;

  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CHUNKS_HPP
