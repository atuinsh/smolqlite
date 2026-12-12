#include "dead.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "chunks.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql =
    "CREATE TABLE main.{0}(grp, ord INTEGER NOT NULL)";

constexpr std::string_view kCreateIndexSql =
    "CREATE INDEX IF NOT EXISTS main.{0}_grp ON {0}(grp, ord)";

constexpr std::string_view kForgetSql =
    "DELETE FROM main.{0} WHERE grp = ?1 AND ord BETWEEN ?2 AND ?3";

}  // namespace

Dead::Dead(sqlextpp::Sqlite3 db, std::int64_t configId)
    : db_(db), config_id_(configId) {}

auto Dead::Name() const -> std::string {
  return std::format("_smolqlite_{}_dead", config_id_);
}

auto Dead::Create(sqlextpp::Sqlite3 db, std::int64_t configId) -> Dead {
  Dead table{db, configId};
  db.Exec(std::format(kCreateSql, table.Name()).c_str());
  table.CreateIndex();
  return table;
}

void Dead::CreateIndex() {
  db_.Exec(std::format(kCreateIndexSql, Name()).c_str());
}

void Dead::Forget(const sqlextpp::AnyValue& group, Chunks::Range orders) {
  auto forget = db_.Prepare(std::format(kForgetSql, Name()));
  forget.Open(group, orders.First, orders.Last).Exec();
}

}  // namespace smolqlite::tables
