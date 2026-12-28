#ifndef SMOLQLITE_CHUNK_CACHE_HPP
#define SMOLQLITE_CHUNK_CACHE_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "buffer.hpp"
#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "lru_cache.hpp"
#include "seen_writes.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "tables/chunks.hpp"
#include "tables/config.hpp"
#include "tables/dictionaries.hpp"

namespace smolqlite {

class ChunkCache {
  struct Caches;

 public:
  class ChunkWriteScope {
   public:
    [[nodiscard]] explicit ChunkWriteScope(sqlextpp::Sqlite3 db);

    ChunkWriteScope(const ChunkWriteScope&) = delete;
    ChunkWriteScope(ChunkWriteScope&&) = delete;
    auto operator=(const ChunkWriteScope&) -> ChunkWriteScope& = delete;
    auto operator=(ChunkWriteScope&&) -> ChunkWriteScope& = delete;

    ~ChunkWriteScope();

   private:
    sqlextpp::Sqlite3 db_;
    Caches& caches_;
  };

  [[nodiscard]] ChunkCache(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db, ConfigId configId)
      -> std::optional<std::reference_wrapper<ChunkCache>>;

  [[nodiscard]] auto Find(const sqlextpp::AnyValue& group, std::int64_t ord)
      -> std::optional<Chunk::Row>;

  void Remember(const sqlextpp::AnyValue& group, std::int64_t chunkId,
                Chunk chunk);

 private:
  // IWYU pragma: no_forward_declare smolqlite::ChunkCache::GroupKey
  class GroupKey {
   public:
    // IWYU pragma: no_forward_declare smolqlite::ChunkCache::GroupKey::Hash
    struct Hash {
      [[nodiscard]] auto operator()(const GroupKey& key) const noexcept
          -> std::size_t;
    };

    [[nodiscard]] explicit GroupKey(const sqlextpp::AnyValue& group);

    [[nodiscard]] auto operator==(const GroupKey& other) const
        -> bool = default;

    [[nodiscard]] auto operator==(const sqlextpp::AnyValue& group) const
        -> bool;

    [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
      return bytes_.size();
    }

   private:
    template <typename F>
    static auto VisitBytes(const sqlextpp::AnyValue& group, const F& visit);

    std::string bytes_;
  };

  struct GroupExtents {
    std::vector<tables::Chunks::Extent> Chunks;

    [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
      return sizeof(GroupExtents) +
             (Chunks.size() * sizeof(tables::Chunks::Extent));
    }
  };

  // IWYU pragma: no_forward_declare smolqlite::ChunkCache::RecentChunk
  struct RecentChunk {
    GroupKey Group;
    std::int64_t Id;
  };

  struct VerifiedChunk {
    ByteBuffer Stored;
    Chunk Decoded;

    [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
      return Stored.capacity() + Decoded.SizeBytes();
    }
  };

  [[nodiscard]] ChunkCache(std::size_t budgetBytes, sqlextpp::Sqlite3 db,
                           ConfigId configId);

  void Refresh();

  void Clear() noexcept;

  [[nodiscard]] auto Decoded(std::int64_t chunkId) -> const Chunk&;

  [[nodiscard]] auto Verified(std::int64_t chunkId) -> const Chunk&;

  sqlextpp::Sqlite3 db_;
  tables::Chunks chunks_;
  ConfigId config_id_;
  SeenWrites seen_writes_;
  bool rollback_can_change_chunks_ = false;
  LruCache<GroupKey, GroupExtents, GroupKey::Hash> extents_;
  LruCache<std::int64_t, Chunk> decoded_;
  LruCache<std::int64_t, VerifiedChunk> verified_;
  std::optional<RecentChunk> recent_;
  ZstdDecoder<tables::Dictionaries> decoder_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_CHUNK_CACHE_HPP
