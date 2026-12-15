#ifndef SMOLQLITE_CHUNK_CACHE_HPP
#define SMOLQLITE_CHUNK_CACHE_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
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

namespace sqlextpp {
struct Identifier;
}  // namespace sqlextpp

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

  [[nodiscard]] ChunkCache(sqlextpp::Sqlite3 db,
                           const sqlextpp::Identifier& schema,
                           ConfigId configId);

  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db, ConfigId configId)
      -> std::optional<ChunkCache&>;

  [[nodiscard]] auto ConfigUid() const noexcept -> std::optional<std::int64_t> {
    return config_uid_;
  }

  [[nodiscard]] auto Find(const sqlextpp::AnyValue& group, std::int64_t ord)
      -> std::optional<Chunk::Row>;

  void Remember(std::int64_t chunkId, Chunk chunk);

 private:
  // IWYU pragma: no_forward_declare smolqlite::ChunkCache::GroupKey
  class GroupKey {
   public:
    // IWYU pragma: no_forward_declare smolqlite::ChunkCache::GroupKey::Hash
    struct Hash {
      [[nodiscard]] auto operator()(const GroupKey& key) const noexcept
          -> std::size_t;
    };

    [[nodiscard]] static auto Of(const sqlextpp::AnyValue& group) -> GroupKey;

    [[nodiscard]] auto operator==(const GroupKey& other) const
        -> bool = default;

    [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
      return bytes_.size();
    }

   private:
    [[nodiscard]] explicit GroupKey(std::string bytes)
        : bytes_(std::move(bytes)) {}

    std::string bytes_;
  };

  struct GroupExtents {
    std::vector<tables::Chunks::Extent> Chunks;

    [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
      return sizeof(GroupExtents) +
             (Chunks.size() * sizeof(tables::Chunks::Extent));
    }
  };

  struct VerifiedChunk {
    ByteBuffer Stored;
    Chunk Decoded;

    [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
      return Stored.capacity() + Decoded.SizeBytes();
    }
  };

  [[nodiscard]] ChunkCache(std::size_t budgetBytes, sqlextpp::Sqlite3 db,
                           const sqlextpp::Identifier& schema,
                           ConfigId configId);

  void Refresh();

  void Clear() noexcept;

  [[nodiscard]] auto Decoded(std::int64_t chunkId) -> const Chunk&;

  [[nodiscard]] auto Verified(std::int64_t chunkId) -> const Chunk&;

  [[nodiscard]] auto Load(std::int64_t chunkId) -> Chunk;

  [[nodiscard]] auto Decode(std::int64_t chunkId,
                            std::span<const std::byte> stored) -> Chunk;

  sqlextpp::Sqlite3 db_;
  tables::Chunks chunks_;
  ConfigId config_id_;
  std::optional<std::int64_t> config_uid_;
  SeenWrites seen_writes_;
  bool rollback_can_change_chunks_ = false;
  LruCache<GroupKey, GroupExtents, GroupKey::Hash> extents_;
  LruCache<std::int64_t, Chunk> decoded_;
  LruCache<std::int64_t, VerifiedChunk> verified_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_CHUNK_CACHE_HPP
