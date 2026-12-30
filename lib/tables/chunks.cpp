#include "chunks.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "checkpoints.hpp"
#include "dead.hpp"
#include "dictionaries.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/ranges.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql = R"(
CREATE TABLE main.{0}(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  grp,
  first_ord INTEGER NOT NULL,
  last_ord INTEGER NOT NULL,
  tier INTEGER NOT NULL,
  row_count INTEGER,
  data BLOB NOT NULL,
  idle_since_ms INTEGER NOT NULL);
CREATE INDEX main.{0}_grp
  ON {0}(grp, first_ord);)";

constexpr std::string_view kAddIdleSinceSql = R"(
ALTER TABLE main.{0} ADD COLUMN idle_since_ms INTEGER NOT NULL DEFAULT {1})";

constexpr std::string_view kAddRowCountSql =
    "ALTER TABLE main.{0} ADD COLUMN row_count INTEGER";

constexpr std::string_view kTierIndexSql = R"(
CREATE INDEX main.{0}_tier
  ON {0}(tier, idle_since_ms);)";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema WHERE type = 'table' AND name = ?1";

constexpr std::string_view kAnySql = "SELECT 1 FROM main.{0} LIMIT 1";

constexpr std::string_view kNewestIdSql = "SELECT max(id) FROM main.{0}";

constexpr std::string_view kClearSql = "DELETE FROM main.{0}";

constexpr std::string_view kDataSql = "SELECT data FROM main.{0} WHERE id = ?1";

constexpr std::string_view kNewestSql =
    "SELECT data FROM main.{0} ORDER BY id DESC";

constexpr std::string_view kStoredBytesSql =
    "SELECT length(data) FROM main.{0} ORDER BY id DESC";

[[nodiscard]] auto DataBlob(const sqlextpp::Cursor& row)
    -> std::span<const std::byte> {
  return row.Blob(0).value_or(std::span<const std::byte>{});
}

constexpr std::string_view kExtentsSql = R"(
SELECT id, first_ord, last_ord FROM main.{0}
 WHERE grp = ?1 ORDER BY first_ord, id)";

constexpr std::string_view kSourcesSql = R"(
SELECT id, first_ord, last_ord, tier, idle_since_ms, length(data) FROM main.{0}
 WHERE grp = ?1 ORDER BY first_ord, id)";

constexpr std::string_view kDeadSourcesSql = R"(
SELECT id, first_ord, last_ord, tier, idle_since_ms, length(data)
  FROM main.{0} AS chunk
 WHERE grp = ?1
   AND EXISTS (
         SELECT 1 FROM main.{1} AS dead
          WHERE dead.grp = ?1
            AND dead.ord BETWEEN chunk.first_ord AND chunk.last_ord)
 ORDER BY first_ord, id)";

constexpr std::string_view kInsertSql = R"(
INSERT INTO main.{0}(grp, first_ord, last_ord, tier, idle_since_ms, row_count, data)
VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7)
RETURNING id)";

constexpr std::string_view kDeleteSql = "DELETE FROM main.{0} WHERE id = ?1";

[[nodiscard]] auto Orders(const sqlextpp::Cursor& row) -> Chunks::Range {
  return {.First = row.Int(1), .Last = row.Int(2)};
}

[[nodiscard]] auto ToSource(const sqlextpp::Cursor& row) -> Chunks::Source {
  enum Field : std::uint8_t {
    kId,
    kFirst,
    kLast,
    kTier,
    kIdleSince,
    kStoredBytes,
  };

  return {
      .Chunk = {.Id = row.Int(kId), .Orders = Orders(row)},
      .Tier = TierId{row.Int(kTier)},
      .IdleSince =
          std::chrono::sys_time<std::chrono::milliseconds>{
              std::chrono::milliseconds{row.Int(kIdleSince)}},
      .StoredBytes = static_cast<std::size_t>(row.Int(kStoredBytes)),
  };
}

}  // namespace

Chunks::Chunks(sqlextpp::Sqlite3 db, ConfigId configId)
    : db_(db), config_id_(configId) {}

auto Chunks::Name() const -> std::string {
  return fmt::format("_smolqlite_{}_chunks", config_id_);
}

auto Chunks::Create(sqlextpp::Sqlite3 db, ConfigId configId) -> Chunks {
  const Chunks table{db, configId};
  db.Exec(fmt::format(kCreateSql, table.Name()).c_str());
  db.Exec(fmt::format(kTierIndexSql, table.Name()).c_str());
  return table;
}

auto Chunks::Exists() const -> bool {
  const auto name = Name();
  auto exists = db_.Prepare(kExistsSql);
  return exists.Open(name).Step();
}

auto Chunks::Empty() const -> bool {
  return !db_.Prepare(fmt::format(kAnySql, Name())).Open().Step();
}

auto Chunks::NewestId() const -> std::int64_t {
  auto newest = db_.Prepare(fmt::format(kNewestIdSql, Name()));
  auto found = newest.Open();
  static_cast<void>(found.Step());
  return found.Int(0);
}

void Chunks::Clear() const {
  db_.Prepare(fmt::format(kClearSql, Name())).Open().Exec();
}

void Chunks::EnsureTiering(const Checkpoints::Checkpoint& first) {
  const auto name = Name();
  if (db_.HasColumn(name, sqlextpp::Identifier{"idle_since_ms"})) {
    return;
  }

  // Pre-tiering chunks were packed by this checkpoint at the latest. A
  // constant default gives them that age without rewriting their blobs.
  db_.Exec(
      fmt::format(kAddIdleSinceSql, name, first.Time.time_since_epoch().count())
          .c_str());
  db_.Exec(fmt::format(kTierIndexSql, name).c_str());
}

void Chunks::EnsureRowCounts() {
  const auto name = Name();
  if (!db_.HasColumn(name, sqlextpp::Identifier{"row_count"})) {
    db_.Exec(fmt::format(kAddRowCountSql, name).c_str());
  }
}

auto Chunks::Data(std::int64_t chunkId) const
    -> sqlextpp::Select<std::span<const std::byte>> {
  return {db_, fmt::format(kDataSql, Name()), DataBlob, chunkId};
}

auto Chunks::Newest() const -> sqlextpp::Select<std::span<const std::byte>> {
  return {db_, fmt::format(kNewestSql, Name()), DataBlob};
}

auto Chunks::StoredBytesUpTo(std::size_t limit) const -> std::size_t {
  auto stored = db_.Prepare(fmt::format(kStoredBytesSql, Name()));
  std::size_t total = 0;

  const auto count = [&](const sqlextpp::Cursor& row) -> bool {
    total += std::min(limit - total, static_cast<std::size_t>(row.Int(0)));
    return total < limit;
  };

  static_cast<void>(std::ranges::all_of(stored.Open(), count));
  return total;
}

auto Chunks::Decoder() const -> ZstdDecoder<Dictionaries> {
  return ZstdDecoder{Dictionaries{db_, config_id_}};
}

auto Chunks::Decode(std::int64_t chunkId,
                    ZstdDecoder<Dictionaries>& decoder) const -> Chunk {
  auto data = db_.Prepare(fmt::format(kDataSql, Name()));
  return Decode(chunkId, data.Open(chunkId), decoder);
}

auto Chunks::Decode(std::int64_t chunkId, sqlextpp::Cursor stored,
                    ZstdDecoder<Dictionaries>& decoder) const -> Chunk {
  if (!stored.Step()) {
    throw MissingChunk{config_id_, chunkId};
  }

  return Decode(chunkId, DataBlob(stored), decoder);
}

auto Chunks::Decode(std::int64_t chunkId, std::span<const std::byte> stored,
                    ZstdDecoder<Dictionaries>& decoder) const -> Chunk {
  try {
    return Chunk::Decode(stored, decoder);
  } catch (const CorruptChunk& err) {
    throw CorruptChunk{config_id_, chunkId, err};
  } catch (const OversizedChunk& err) {
    throw OversizedChunk{config_id_, chunkId, err};
  }
}

auto Chunks::Extents(const sqlextpp::AnyValue& group) const
    -> std::vector<Extent> {
  auto extents = db_.Prepare(fmt::format(kExtentsSql, Name()));
  return extents.Open(group) |
         std::views::transform([](const sqlextpp::Cursor& row) -> Extent {
           return {.Id = row.Int(0), .Orders = Orders(row)};
         }) |
         sqlextpp::ToVector{};
}

auto Chunks::DeadSources(const sqlextpp::AnyValue& group) const
    -> std::vector<Source> {
  const Dead dead{db_, config_id_};
  auto sources = db_.Prepare(fmt::format(kDeadSourcesSql, Name(), dead.Name()));
  return sources.Open(group) | std::views::transform(ToSource) |
         sqlextpp::ToVector{};
}

Chunks::Writer::Writer(const Chunks& table)
    : ranges_(table.db_.Prepare(fmt::format(kExtentsSql, table.Name()))),
      insert_(table.db_.Prepare(fmt::format(kInsertSql, table.Name()))) {}

auto Chunks::Writer::Ranges(const sqlextpp::AnyValue& group)
    -> std::vector<Range> {
  return ranges_.Open(group) | std::views::transform(Orders) |
         sqlextpp::ToVector{};
}

auto Chunks::Writer::Insert(const Entry& entry) -> std::int64_t {
  auto inserted = insert_.Open(
      entry.Group, entry.Orders.First, entry.Orders.Last, entry.Tier.Value,
      static_cast<std::int64_t>(entry.IdleSince.time_since_epoch().count()),
      entry.RowCount, entry.Data);
  if (!inserted.Step()) {
    throw sqlextpp::exception::Internal{};
  }

  return inserted.Int(0);
}

Chunks::Rewriter::Rewriter(const Chunks& table)
    : table_(table),
      sources_(table.db_.Prepare(fmt::format(kSourcesSql, table.Name()))),
      data_(table.db_.Prepare(fmt::format(kDataSql, table.Name()))),
      delete_(table.db_.Prepare(fmt::format(kDeleteSql, table.Name()))) {}

auto Chunks::Rewriter::Sources(const sqlextpp::AnyValue& group)
    -> std::vector<Source> {
  return sources_.Open(group) | std::views::transform(ToSource) |
         sqlextpp::ToVector{};
}

auto Chunks::Rewriter::Decode(std::int64_t chunkId,
                              ZstdDecoder<Dictionaries>& decoder) -> Chunk {
  return table_.Decode(chunkId, data_.Open(chunkId), decoder);
}

void Chunks::Rewriter::Delete(std::int64_t chunkId) {
  delete_.Open(chunkId).Exec();
}

}  // namespace smolqlite::tables
