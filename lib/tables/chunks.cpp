#include "chunks.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>

#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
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
SELECT id, data FROM main.{0}
 WHERE grp = ?1 AND first_ord <= ?2 AND last_ord >= ?2
 ORDER BY first_ord DESC)";

}  // namespace

Chunks::Lookup::Lookup(sqlextpp::Sqlite3 db, std::string_view sql,
                       const sqlextpp::AnyValue& group, std::int64_t ord)
    : query_(db.Prepare(sql)), stored_(query_.Rows(), ToStored{}) {
  query_.Bind(group, ord);
}

auto Chunks::Lookup::ToStored::operator()(const sqlextpp::Query& row) const
    -> Stored {
  return {
      .Id = row.Int(0),
      .Data = row.Blob(1).value_or(std::span<const std::byte>{}),
  };
}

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
    -> Lookup {
  return Lookup{db_, std::format(kCoveringSql, Name()), group, ord};
}

}  // namespace smolqlite::tables
