#include "chunk_cache.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>

#include "algos.hpp"
#include "chunk.hpp"
#include "fxns/column.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/client_data.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "tables/chunks.hpp"
#include "tables/config.hpp"

namespace smolqlite {

namespace {

constexpr auto kChunkCaches = "smolqlite_chunk_caches";

struct UnknownConfig final : public sqlextpp::exception::Base {
  [[nodiscard]] UnknownConfig(const sqlextpp::Identifier& schema,
                              ConfigId configId)
      : sqlextpp::exception::Base(std::format(
            "{}._smolqlite_config has no id {}", schema.Quoted(), configId)) {}
};

[[nodiscard]] auto CacheSizeBytes(sqlextpp::Sqlite3 db,
                                  const sqlextpp::Identifier& schema,
                                  ConfigId configId) -> std::size_t {
  const auto options = tables::Config{db, schema}.Options(configId);
  if (!options) {
    throw UnknownConfig{schema, configId};
  }

  return fxns::MergeColumn::Options::FromJson(*options).CacheSizeBytes;
}

}  // namespace

auto ChunkCache::GroupKey::Hash::operator()(const GroupKey& key) const noexcept
    -> std::size_t {
  return std::hash<std::string>{}(key.bytes_);
}

auto ChunkCache::GroupKey::Of(const sqlextpp::AnyValue& group) -> GroupKey {
  auto bytes = std::string(1, static_cast<char>(group.index()));
  std::visit(
      Overloaded{
          [&bytes](std::int64_t integer) -> void {
            bytes.append_range(
                std::bit_cast<std::array<char, sizeof integer>>(integer));
          },
          [&bytes](double real) -> void {
            bytes.append_range(
                std::bit_cast<std::array<char, sizeof real>>(real));
          },
          [&bytes](std::string_view text) -> void { bytes.append(text); },
          [&bytes](std::span<const std::byte> blob) -> void {
            bytes.append(reinterpret_cast<const char*>(blob.data()),
                         blob.size());
          },
      },
      group);
  return GroupKey{std::move(bytes)};
}

ChunkCache::ChunkCache(sqlextpp::Sqlite3 db, const sqlextpp::Identifier& schema,
                       ConfigId configId)
    : ChunkCache(CacheSizeBytes(db, schema, configId), db, schema, configId) {}

ChunkCache::ChunkCache(std::size_t budgetBytes, sqlextpp::Sqlite3 db,
                       const sqlextpp::Identifier& schema, ConfigId configId)
    : db_(db),
      chunks_(db, schema, configId),
      config_(db, schema),
      config_id_(configId),
      seen_writes_(SeenWrites::Of(db)),
      extents_(budgetBytes),
      decoded_(budgetBytes),
      verified_(budgetBytes) {}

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
    -> std::optional<ChunkCache&> {
  auto& caches = db.ClientData().TryEmplace<Caches>(kChunkCaches).first;
  if (caches.RollbackCanChangeChunks && db.IsAutocommit()) {
    caches.Clear();
    caches.RollbackCanChangeChunks = false;
  }

  if (!caches.ByConfig.contains(configId) &&
      !tables::Chunks{db, configId}.Exists()) {
    return std::nullopt;
  }

  auto& cache =
      caches.ByConfig
          .try_emplace(configId, db, sqlextpp::Identifier{"main"}, configId)
          .first->second;
  cache.rollback_can_change_chunks_ = caches.RollbackCanChangeChunks;
  return cache;
}

auto ChunkCache::HasConfigUid(std::int64_t uid) -> bool {
  if (config_uid_ != uid) {
    config_uid_ = config_.Uid(config_id_);
  }

  return config_uid_ == uid;
}

auto ChunkCache::Find(const sqlextpp::AnyValue& group, std::int64_t ord)
    -> std::optional<Chunk::Row> {
  Refresh();

  const auto& extents =
      extents_
          .GetOrInsert(GroupKey::Of(group),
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

void ChunkCache::Remember(std::int64_t chunkId, Chunk chunk) {
  Refresh();

  static_cast<void>(decoded_.GetOrInsert(
      chunkId, [&chunk] -> Chunk { return std::move(chunk); }));
}

void ChunkCache::Refresh() {
  if (const auto seen = SeenWrites::Of(db_); seen != seen_writes_) {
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
}

auto ChunkCache::Decoded(std::int64_t chunkId) -> const Chunk& {
  if (rollback_can_change_chunks_) {
    return Verified(chunkId);
  }

  return decoded_.GetOrInsert(
      chunkId, [this, chunkId] -> Chunk { return Load(chunkId); });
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
        .Stored = std::ranges::to<ByteBuffer>(stored),
        .Decoded = Decode(chunkId, stored),
    };
  };
  if (const auto& cached = verified_.GetOrInsert(chunkId, verify);
      std::ranges::equal(cached.Stored, stored)) {
    return cached.Decoded;
  }

  verified_.Clear();
  return verified_.GetOrInsert(chunkId, verify).Decoded;
}

auto ChunkCache::Load(std::int64_t chunkId) -> Chunk {
  auto stored = chunks_.Data(chunkId);
  const auto data = stored.begin();
  if (data == stored.end()) {
    throw MissingChunk{config_id_, chunkId};
  }

  return Decode(chunkId, *data);
}

auto ChunkCache::Decode(std::int64_t chunkId, std::span<const std::byte> stored)
    -> Chunk {
  try {
    return Chunk::Decode(stored, zstd_);
  } catch (const CorruptChunk& err) {
    throw CorruptChunk{config_id_, chunkId, err};
  } catch (const OversizedChunk& err) {
    throw OversizedChunk{config_id_, chunkId, err};
  }
}

}  // namespace smolqlite
