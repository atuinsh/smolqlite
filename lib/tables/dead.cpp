#include "dead.hpp"

#include <fmt/format.h>

#include <optional>
#include <string>
#include <string_view>

#include "chunks.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql = R"(
CREATE TABLE main.{0}(
  grp NOT NULL,
  ord INTEGER NOT NULL,
  PRIMARY KEY (grp, ord)) WITHOUT ROWID)";

constexpr std::string_view kGroupsSql = "SELECT DISTINCT grp FROM main.{0}";

constexpr std::string_view kForgetSql =
    "DELETE FROM main.{0} WHERE grp = ?1 AND ord BETWEEN ?2 AND ?3";

}  // namespace

Dead::Dead(sqlextpp::Sqlite3 db, ConfigId configId)
    : db_(db), config_id_(configId) {}

auto Dead::Name() const -> std::string {
  return fmt::format("_smolqlite_{}_dead", config_id_);
}

auto Dead::Create(sqlextpp::Sqlite3 db, ConfigId configId) -> Dead {
  const Dead table{db, configId};
  db.Exec(fmt::format(kCreateSql, table.Name()).c_str());
  return table;
}

auto Dead::Groups() const -> sqlextpp::Select<sqlextpp::AnyValue> {
  return {
      db_,
      fmt::format(kGroupsSql, Name()),
      [](const sqlextpp::Cursor& row) -> sqlextpp::AnyValue {
        return row.Any(0).value();
      },
  };
}

Dead::Writer::Writer(const Dead& table)
    : forget_(table.db_.Prepare(fmt::format(kForgetSql, table.Name()))) {}

void Dead::Writer::Forget(const sqlextpp::AnyValue& group,
                          Chunks::Range orders) {
  forget_.Open(group, orders.First, orders.Last).Exec();
}

}  // namespace smolqlite::tables
