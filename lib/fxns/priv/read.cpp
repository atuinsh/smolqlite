#include "read.hpp"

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
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "../../algos.hpp"
#include "../../chunk.hpp"
#include "../../compressors/zstd.hpp"
#include "../../lru_cache.hpp"
#include "../../tables/tables.hpp"
#include "../column.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/storage_class.hpp"

namespace smolqlite::fxns::priv {

namespace {

constexpr auto kChunkCaches = "smolqlite_chunk_caches";

[[nodiscard]] auto CacheSizeBytes(sqlextpp::Sqlite3 db, std::int64_t configId)
    -> std::size_t {
  return tables::Config{db}
      .Options(configId)
      .transform([](const std::string& json) -> std::size_t {
        return MergeColumn::Options::FromJson(json).CacheSizeBytes;
      })
      .value_or(MergeColumn::Options::kDefaultCacheSizeBytes);
}

[[nodiscard]] auto ResultOf(const Chunk::Row& row,
                            sqlextpp::TextEncoding encoding) -> Read::Result {
  return std::visit(Overloaded{
                        [encoding](std::string_view text) -> Read::Result {
                          return sqlextpp::EncodedTextView{
                              .Bytes = std::as_bytes(std::span{text}),
                              .Encoding = encoding,
                          };
                        },
                        [](std::span<const std::byte> blob) -> Read::Result {
                          return sqlextpp::AnyValue{blob};
                        },
                    },
                    row);
}

class GroupKey {
 public:
  struct Hash {
    [[nodiscard]] auto operator()(const GroupKey& key) const noexcept
        -> std::size_t {
      return std::hash<std::string>{}(key.bytes_);
    }
  };

  [[nodiscard]] static auto Of(const sqlextpp::AnyValue& group) -> GroupKey {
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

  [[nodiscard]] auto operator==(const GroupKey& other) const -> bool = default;

  [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
    return bytes_.size();
  }

 private:
  [[nodiscard]] explicit GroupKey(std::string bytes)
      : bytes_(std::move(bytes)) {}

  std::string bytes_;
};

struct Revision {
  std::int64_t Changes;
  unsigned int DataVersion;

  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db) -> Revision {
    return {.Changes = db.TotalChanges(), .DataVersion = db.DataVersion()};
  }

  [[nodiscard]] auto operator==(const Revision& other) const -> bool = default;
};

struct GroupExtents {
  std::vector<tables::Chunks::Extent> Chunks;

  [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
    return sizeof(GroupExtents) +
           (Chunks.size() * sizeof(tables::Chunks::Extent));
  }
};

class ChunkCache {
 public:
  [[nodiscard]] ChunkCache(sqlextpp::Sqlite3 db, std::int64_t configId)
      : ChunkCache(CacheSizeBytes(db, configId), db, configId) {}

  [[nodiscard]] auto Find(const sqlextpp::AnyValue& group, std::int64_t ord)
      -> std::optional<Read::Result> {
    if (const auto revision = Revision::Of(db_); revision != revision_) {
      extents_.Clear();
      decoded_.Clear();
      revision_ = revision;
    }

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
      const Chunk& chunk = Decoded(extent.Id);
      if (const auto row = chunk.Find(ord)) {
        return ResultOf(*row, chunk.Encoding());
      }
    }

    return std::nullopt;
  }

 private:
  [[nodiscard]] ChunkCache(std::size_t budgetBytes, sqlextpp::Sqlite3 db,
                           std::int64_t configId)
      : db_(db),
        chunks_(db, configId),
        config_id_(configId),
        revision_(Revision::Of(db)),
        extents_(budgetBytes),
        decoded_(budgetBytes) {}

  [[nodiscard]] auto Decoded(std::int64_t chunkId) -> const Chunk& {
    return decoded_.GetOrInsert(
        chunkId, [this, chunkId] -> Chunk { return Load(chunkId); });
  }

  [[nodiscard]] auto Load(std::int64_t chunkId) -> Chunk {
    auto stored = chunks_.Data(chunkId);
    const auto data = stored.begin();
    if (data == stored.end()) {
      throw MissingChunk{config_id_, chunkId};
    }

    try {
      return Chunk::Decode(*data, zstd_);
    } catch (const CorruptChunk& err) {
      throw CorruptChunk{config_id_, chunkId, err};
    } catch (const OversizedChunk& err) {
      throw OversizedChunk{config_id_, chunkId, err};
    }
  }

  sqlextpp::Sqlite3 db_;
  tables::Chunks chunks_;
  std::int64_t config_id_;
  Revision revision_;
  LruCache<GroupKey, GroupExtents, GroupKey::Hash> extents_;
  LruCache<std::int64_t, Chunk> decoded_;
  ZstdCompressor zstd_;
};

using ChunkCaches = std::unordered_map<std::int64_t, ChunkCache>;

}  // namespace

auto Read::operator()(sqlextpp::Context& ctx, std::int64_t configId,
                      sqlextpp::Value inlineColumn,
                      std::optional<sqlextpp::AnyValue> group,
                      std::optional<sqlextpp::AnyValue> ord) const -> Result {
  if (inlineColumn.Class() != sqlextpp::StorageClass::kBlob ||
      !inlineColumn.As<std::span<const std::byte>>().empty()) {
    return inlineColumn;
  }

  const auto* const order = ord ? std::get_if<std::int64_t>(&*ord) : nullptr;
  if (!group || order == nullptr) {
    return inlineColumn;
  }

  auto db = ctx.Db();
  return db.ClientData()
      .TryEmplace<ChunkCaches>(kChunkCaches)
      .first.try_emplace(configId, db, configId)
      .first->second.Find(*group, *order)
      .value_or(inlineColumn);
}

}  // namespace smolqlite::fxns::priv
