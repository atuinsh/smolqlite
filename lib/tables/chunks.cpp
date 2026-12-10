#include "chunks.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

constexpr std::string_view kCoveringSql = R"(
SELECT id FROM main.{0}
 WHERE grp = ?1 AND first_ord <= ?2 AND last_ord >= ?2
 ORDER BY first_ord DESC)";

constexpr std::string_view kDataSql = "SELECT data FROM main.{0} WHERE id = ?1";

constexpr std::string_view kRangesSql = R"(
SELECT first_ord, last_ord FROM main.{0} WHERE grp = ?1 ORDER BY first_ord)";

constexpr std::string_view kInsertSql = R"(
INSERT INTO main.{0}(grp, first_ord, last_ord, tier, data)
VALUES (?1, ?2, ?3, ?4, ?5))";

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

auto Chunks::Covering(const sqlextpp::AnyValue& group, std::int64_t ord) const
    -> sqlextpp::Select<std::int64_t> {
  return {
      db_,
      std::format(kCoveringSql, Name()),
      [](const sqlextpp::Query& row) -> std::int64_t { return row.Int(0); },
      group,
      ord,
  };
}

auto Chunks::Data(std::int64_t chunkId) const
    -> sqlextpp::Select<std::span<const std::byte>> {
  return {
      db_,
      std::format(kDataSql, Name()),
      [](const sqlextpp::Query& row) -> std::span<const std::byte> {
        return row.Blob(0).value_or(std::span<const std::byte>{});
      },
      chunkId,
  };
}

auto Chunks::Ranges(const sqlextpp::AnyValue& group) const
    -> std::vector<Range> {
  auto ranges = db_.Prepare(std::format(kRangesSql, Name()));
  return ranges.Bind(group).Rows() |
         std::views::transform([](const sqlextpp::Query& row) -> Range {
           return {.First = row.Int(0), .Last = row.Int(1)};
         }) |
         std::ranges::to<std::vector>();
}

void Chunks::Insert(const Entry& entry) {
  auto insert = db_.Prepare(std::format(kInsertSql, Name()));
  static_cast<void>(insert
                        .Bind(entry.Group, entry.Orders.First,
                              entry.Orders.Last, entry.Tier, entry.Data)
                        .Step());
}

}  // namespace smolqlite::tables
