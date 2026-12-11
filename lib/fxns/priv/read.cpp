#include "read.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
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

struct Group
    : std::variant<std::int64_t, double, std::string, std::vector<std::byte>> {
  using variant::variant;

  [[nodiscard]] static auto From(const sqlextpp::AnyValue& value) -> Group {
    return std::visit(
        Overloaded{
            [](std::int64_t integer) -> Group { return integer; },
            [](double real) -> Group { return real; },
            [](std::string_view text) -> Group { return std::string{text}; },
            [](std::span<const std::byte> blob) -> Group {
              return std::vector<std::byte>{blob.begin(), blob.end()};
            },
        },
        value);
  }

  [[nodiscard]] auto Is(const sqlextpp::AnyValue& value) const -> bool {
    return std::visit(
        Overloaded{
            [](std::int64_t owned, std::int64_t other) -> bool {
              return owned == other;
            },
            [](double owned, double other) -> bool { return owned == other; },
            [](const std::string& owned, std::string_view other) -> bool {
              return owned == other;
            },
            [](const std::vector<std::byte>& owned,
               std::span<const std::byte> other) -> bool {
              return std::ranges::equal(owned, other);
            },
            [](const auto& /*owned*/, const auto& /*other*/) -> bool {
              return false;
            },
        },
        *this, value);
  }
};

class ChunkCache {
 public:
  [[nodiscard]] ChunkCache(sqlextpp::Sqlite3 db, std::int64_t configId)
      : db_(db),
        chunks_(db, configId),
        config_id_(configId),
        changes_(db.TotalChanges()),
        decoded_(CacheSizeBytes(db, configId)) {}

  [[nodiscard]] auto Find(const sqlextpp::AnyValue& group, std::int64_t ord)
      -> std::optional<Chunk::Row> {
    if (const auto changes = db_.TotalChanges(); changes != changes_) {
      decoded_.Clear();
      extents_.reset();
      changes_ = changes;
    }

    if (!extents_ || !extents_->Of.Is(group)) {
      extents_.emplace(Group::From(group), chunks_.Extents(group));
    }

    const auto& extents = extents_->Chunks;
    const auto later = std::ranges::upper_bound(
        extents, ord, {},
        [](const tables::Chunks::Extent& extent) -> std::int64_t {
          return extent.Orders.First;
        });
    for (const auto& extent :
         std::ranges::subrange{extents.begin(), later} | std::views::reverse) {
      if (extent.Orders.Last < ord) {
        continue;
      }

      if (const auto row = Decoded(extent.Id).Find(ord)) {
        return row;
      }
    }

    return std::nullopt;
  }

 private:
  struct GroupExtents {
    Group Of;
    std::vector<tables::Chunks::Extent> Chunks;
  };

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
  std::int64_t changes_;
  std::optional<GroupExtents> extents_;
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

  const auto row = ctx.AuxData()
                       .TryEmplace<ChunkCache, 0>(ctx.Db(), configId)
                       .first.Find(group, ord);
  if (!row) {
    return inlineColumn;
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

}  // namespace smolqlite::fxns::priv
