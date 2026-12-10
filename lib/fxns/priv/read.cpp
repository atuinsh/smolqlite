#include "read.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../../algos.hpp"
#include "../../chunk.hpp"
#include "../../compressors/zstd.hpp"
#include "../../lru_cache.hpp"
#include "../../tables/tables.hpp"
#include "../column.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::fxns::priv {

namespace {

[[nodiscard]] auto CacheSizeBytes(sqlextpp::Sqlite3 db, std::int64_t configId)
    -> std::size_t {
  return tables::Config{db}
      .Options(configId)
      .transform([](const std::string& json) -> std::size_t {
        return MergeColumn::Options::FromJson(json).CacheSizeBytes;
      })
      .value_or(MergeColumn::Options::kDefaultCacheSizeBytes);
}

class ChunkCache {
 public:
  [[nodiscard]] ChunkCache(sqlextpp::Sqlite3 db, std::int64_t configId)
      : db_(db),
        chunks_(db, configId),
        config_id_(configId),
        changes_(db.TotalChanges()),
        decoded_(CacheSizeBytes(db, configId)) {}

  [[nodiscard]] auto Get(std::int64_t chunkId) -> const Chunk& {
    if (const auto changes = db_.TotalChanges(); changes != changes_) {
      decoded_.Clear();
      changes_ = changes;
    }

    return decoded_.GetOrInsert(
        chunkId, [this, chunkId] -> Chunk { return Load(chunkId); });
  }

 private:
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
  std::int64_t changes_;
  LruCache<std::int64_t, Chunk> decoded_;
  ZstdCompressor zstd_;
};

}  // namespace

auto Read::operator()(sqlextpp::Context& ctx, std::int64_t configId,
                      std::optional<sqlextpp::AnyValue> inlineColumn,
                      sqlextpp::AnyValue group, std::int64_t ord) const
    -> std::optional<Result> {
  if (!inlineColumn) {
    return std::nullopt;
  }

  if (const auto* const blob =
          std::get_if<std::span<const std::byte>>(&*inlineColumn);
      blob == nullptr || !blob->empty()) {
    return inlineColumn;
  }

  const auto db = ctx.Db();
  auto& cache = ctx.AuxData().TryEmplace<ChunkCache, 0>(db, configId).first;

  for (const std::int64_t chunk_id :
       tables::Chunks{db, configId}.Covering(group, ord)) {
    const auto row = cache.Get(chunk_id).Find(ord);
    if (!row) {
      continue;
    }

    return std::visit(
        Overloaded{
            [](std::string_view text) -> Result { return std::string{text}; },
            [](std::span<const std::byte> blob) -> Result {
              return std::vector<std::byte>{blob.begin(), blob.end()};
            },
        },
        *row);
  }

  return inlineColumn;
}

}  // namespace smolqlite::fxns::priv
