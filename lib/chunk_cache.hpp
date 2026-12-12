#ifndef SMOLQLITE_CHUNK_CACHE_HPP
#define SMOLQLITE_CHUNK_CACHE_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "lru_cache.hpp"
#include "seen_writes.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "tables/chunks.hpp"

namespace sqlextpp {
struct Identifier;
}  // namespace sqlextpp

namespace smolqlite {

class ChunkCache {
 public:
  [[nodiscard]] ChunkCache(sqlextpp::Sqlite3 db,
                           const sqlextpp::Identifier& schema,
                           std::int64_t configId);

  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db, std::int64_t configId)
      -> ChunkCache&;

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

  [[nodiscard]] ChunkCache(std::size_t budgetBytes, sqlextpp::Sqlite3 db,
                           const sqlextpp::Identifier& schema,
                           std::int64_t configId);

  void Refresh();

  [[nodiscard]] auto Decoded(std::int64_t chunkId) -> const Chunk&;

  [[nodiscard]] auto Load(std::int64_t chunkId) -> Chunk;

  sqlextpp::Sqlite3 db_;
  tables::Chunks chunks_;
  std::int64_t config_id_;
  std::optional<std::int64_t> config_uid_;
  SeenWrites seen_writes_;
  LruCache<GroupKey, GroupExtents, GroupKey::Hash> extents_;
  LruCache<std::int64_t, Chunk> decoded_;
  ZstdCompressor zstd_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_CHUNK_CACHE_HPP
