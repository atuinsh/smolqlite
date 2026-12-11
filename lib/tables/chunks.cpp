#include "chunks.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/any_value.hpp"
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
  data BLOB NOT NULL);
CREATE INDEX main.{0}_grp
  ON {0}(grp, first_ord);)";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema WHERE type = 'table' AND name = ?1";

constexpr std::string_view kDataSql = "SELECT data FROM main.{0} WHERE id = ?1";

constexpr std::string_view kNewestSql =
    "SELECT data FROM main.{0} ORDER BY id DESC";

constexpr std::string_view kStoredBytesSql =
    "SELECT total(length(data)) FROM main.{0}";

constexpr std::string_view kExtentsSql = R"(
SELECT id, first_ord, last_ord FROM main.{0}
 WHERE grp = ?1 ORDER BY first_ord, id)";

constexpr std::string_view kInsertSql = R"(
INSERT INTO main.{0}(grp, first_ord, last_ord, tier, data)
VALUES (?1, ?2, ?3, ?4, ?5)
RETURNING id)";

}  // namespace

Chunks::Chunks(sqlextpp::Sqlite3 db, std::int64_t configId)
    : db_(db), config_id_(configId) {}

auto Chunks::Name() const -> std::string {
  return std::format("_smolqlite_{}_chunks", config_id_);
}

auto Chunks::Create(sqlextpp::Sqlite3 db, std::int64_t configId) -> Chunks {
  const Chunks table{db, configId};
  db.Exec(std::format(kCreateSql, table.Name()).c_str());
  return table;
}

auto Chunks::Exists() const -> bool {
  const auto name = Name();
  auto exists = db_.Prepare(kExistsSql);
  return exists.Open(name).Step();
}

auto Chunks::Data(std::int64_t chunkId) const
    -> sqlextpp::Select<std::span<const std::byte>> {
  return {
      db_,
      std::format(kDataSql, Name()),
      [](const sqlextpp::Cursor& row) -> std::span<const std::byte> {
        return row.Blob(0).value_or(std::span<const std::byte>{});
      },
      chunkId,
  };
}

auto Chunks::Newest() const -> sqlextpp::Select<std::span<const std::byte>> {
  return {
      db_,
      std::format(kNewestSql, Name()),
      [](const sqlextpp::Cursor& row) -> std::span<const std::byte> {
        return row.Blob(0).value_or(std::span<const std::byte>{});
      },
  };
}

auto Chunks::StoredBytes() const -> std::int64_t {
  auto stored = db_.Prepare(std::format(kStoredBytesSql, Name()));
  auto total = stored.Open();
  return total.Step() ? total.Int(0) : 0;
}

auto Chunks::Extents(const sqlextpp::AnyValue& group) const
    -> std::vector<Extent> {
  auto extents = db_.Prepare(std::format(kExtentsSql, Name()));
  return extents.Open(group) |
         std::views::transform([](const sqlextpp::Cursor& row) -> Extent {
           return {
               .Id = row.Int(0),
               .Orders = {.First = row.Int(1), .Last = row.Int(2)},
           };
         }) |
         std::ranges::to<std::vector>();
}

auto Chunks::Ranges(const sqlextpp::AnyValue& group) const
    -> std::vector<Range> {
  return Extents(group) | std::views::transform(&Extent::Orders) |
         std::ranges::to<std::vector>();
}

auto Chunks::Insert(const Entry& entry) -> std::int64_t {
  auto insert = db_.Prepare(std::format(kInsertSql, Name()));
  auto inserted = insert.Open(entry.Group, entry.Orders.First,
                              entry.Orders.Last, entry.Tier, entry.Data);
  if (!inserted.Step()) {
    throw sqlextpp::exception::Internal{};
  }

  return inserted.Int(0);
}

}  // namespace smolqlite::tables
