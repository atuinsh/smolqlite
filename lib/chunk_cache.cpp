#include "chunk_cache.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

#include "algos.hpp"
#include "chunk.hpp"
#include "fxns/column.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/client_data.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "tables/chunks.hpp"
#include "tables/config.hpp"

namespace smolqlite {

namespace {

constexpr auto kChunkCaches = "smolqlite_chunk_caches";

[[nodiscard]] auto CacheSizeBytes(sqlextpp::Sqlite3 db, ConfigId configId)
    -> std::size_t {
  const tables::Config config{db};
  config.RequireKnownFormat(configId);
  return config.Options(configId)
      .transform([](const std::string& json) -> std::size_t {
        return fxns::MergeColumn::Options::FromJson(json).CacheSizeBytes;
      })
      .value_or(fxns::MergeColumn::Options::kDefaultCacheSizeBytes);
}

}  // namespace

auto ChunkCache::GroupKey::Hash::operator()(const GroupKey& key) const noexcept
    -> std::size_t {
  return std::hash<std::string>{}(key.bytes_);
}

template <typename F>
auto ChunkCache::GroupKey::VisitBytes(const sqlextpp::AnyValue& group,
                                      const F& visit) {
  return std::visit(Overloaded{
      [&visit]<typename T>
        requires std::is_arithmetic_v<T>
      (T number) -> auto {
        const auto bytes =
            std::bit_cast<std::array<char, sizeof number>>(number);
        return visit(std::string_view{bytes});
      },
      [&visit](std::string_view text) -> auto { return visit(text); },
      [&visit](std::span<const std::byte> blob) -> auto {
        return visit(std::string_view{
            reinterpret_cast<const char*>(blob.data()), blob.size()});
      },
      },
      group);
}

ChunkCache::GroupKey::GroupKey(const sqlextpp::AnyValue& group)
    : bytes_(1, static_cast<char>(group.index())) {
  VisitBytes(group,
             [this](std::string_view bytes) -> void { bytes_.append(bytes); });
}

auto ChunkCache::GroupKey::operator==(const sqlextpp::AnyValue& group) const
    -> bool {
  return bytes_.front() == static_cast<char>(group.index()) &&
         VisitBytes(group, [this](std::string_view bytes) -> bool {
           return std::string_view{bytes_}.substr(1) == bytes;
         });
}

ChunkCache::ChunkCache(sqlextpp::Sqlite3 db, ConfigId configId)
    : ChunkCache(CacheSizeBytes(db, configId), db, configId) {}

ChunkCache::ChunkCache(std::size_t budgetBytes, sqlextpp::Sqlite3 db,
                       ConfigId configId)
    : db_(db),
      chunks_(db, configId),
      config_id_(configId),
      seen_writes_(SeenWrites::Of(db)),
      extents_(budgetBytes),
      decoded_(budgetBytes),
      verified_(budgetBytes),
      decoder_(chunks_.Decoder()) {}

struct ChunkCache::Caches {
  std::unordered_map<ConfigId, ChunkCache> ByConfig;
  bool RollbackCanChangeChunks = false;

  void Clear() noexcept {
    for (auto& cache : ByConfig | std::views::values) {
      cache.Clear();
    }
  }
};

ChunkCache::ChunkWriteScope::ChunkWriteScope(sqlextpp::Sqlite3 db)
    : db_(db), caches_(db.ClientData().TryEmplace<Caches>(kChunkCaches).first) {
  caches_.Clear();
  caches_.RollbackCanChangeChunks = false;
}

ChunkCache::ChunkWriteScope::~ChunkWriteScope() {
  caches_.Clear();
  caches_.RollbackCanChangeChunks = !db_.IsAutocommit();
}

auto ChunkCache::Of(sqlextpp::Sqlite3 db, ConfigId configId)
    -> std::optional<std::reference_wrapper<ChunkCache>> {
  auto& caches = db.ClientData().TryEmplace<Caches>(kChunkCaches).first;
  if (caches.RollbackCanChangeChunks && db.IsAutocommit()) {
    caches.Clear();
    caches.RollbackCanChangeChunks = false;
  }

  auto found = caches.ByConfig.find(configId);
  if (found == caches.ByConfig.end()) {
    if (!tables::Chunks{db, configId}.Exists()) {
      return std::nullopt;
    }
    found = caches.ByConfig.emplace(configId, ChunkCache{db, configId}).first;
  }

  auto& cache = found->second;
  cache.rollback_can_change_chunks_ = caches.RollbackCanChangeChunks;
  return cache;
}

auto ChunkCache::Find(const sqlextpp::AnyValue& group, std::int64_t ord)
    -> std::optional<Chunk::Row> {
  Refresh();

  // MarkPacked evaluates the generated column for the chunk just written.
  // Other orders in the same group still need the full extent lookup.
  if (recent_ && recent_->Group == group) {
    if (const auto row = Decoded(recent_->Id).Find(ord)) {
      return row;
    }
  }

  const auto& extents =
      extents_
          .GetOrInsert(group,
                       [this, &group] -> GroupExtents {
                         return {.Chunks = chunks_.Extents(group)};
                       })
          .Chunks;

  const auto later = std::ranges::upper_bound(
      extents, ord, {},
      [](const tables::Chunks::Extent& extent) -> std::int64_t {
        return extent.Orders.First;
      });

  const auto covers = [ord](const tables::Chunks::Extent& extent) -> bool {
    return extent.Orders.Last >= ord;
  };

  for (const auto& extent : std::ranges::subrange{extents.begin(), later} |
                                std::views::reverse |
                                std::views::filter(covers)) {
    if (const auto row = Decoded(extent.Id).Find(ord)) {
      return row;
    }
  }

  return std::nullopt;
}

void ChunkCache::Remember(const sqlextpp::AnyValue& group, std::int64_t chunkId,
                          Chunk chunk) {
  Refresh();

  static_cast<void>(decoded_.GetOrInsert(
      chunkId, [&chunk] -> Chunk { return std::move(chunk); }));
  recent_.emplace(GroupKey{group}, chunkId);
}

void ChunkCache::Refresh() {
  if (const auto seen = SeenWrites::Of(db_); seen != seen_writes_) {
    if (seen.Others != seen_writes_.Others) {
      tables::Config{db_}.RequireKnownFormat(config_id_);
    }

    Clear();
    seen_writes_ = seen;
  }

  if (rollback_can_change_chunks_) {
    extents_.Clear();
  }
}

void ChunkCache::Clear() noexcept {
  extents_.Clear();
  decoded_.Clear();
  verified_.Clear();
  recent_.reset();
  decoder_.ClearDictionary();
}

auto ChunkCache::Decoded(std::int64_t chunkId) -> const Chunk& {
  if (rollback_can_change_chunks_) {
    return Verified(chunkId);
  }

  return decoded_.GetOrInsert(chunkId, [this, chunkId] -> Chunk {
    return chunks_.Decode(chunkId, decoder_);
  });
}

auto ChunkCache::Verified(std::int64_t chunkId) -> const Chunk& {
  auto rows = chunks_.Data(chunkId);
  const auto data = rows.begin();
  if (data == rows.end()) {
    throw MissingChunk{config_id_, chunkId};
  }

  const std::span<const std::byte> stored = *data;
  const auto verify = [this, chunkId, stored] -> VerifiedChunk {
    return {
        .Stored = ByteBuffer(stored.begin(), stored.end()),
        .Decoded = chunks_.Decode(chunkId, stored, decoder_),
    };
  };
  if (const auto& cached = verified_.GetOrInsert(chunkId, verify);
      std::ranges::equal(cached.Stored, stored)) {
    return cached.Decoded;
  }

  verified_.Clear();
  return verified_.GetOrInsert(chunkId, verify).Decoded;
}

}  // namespace smolqlite
