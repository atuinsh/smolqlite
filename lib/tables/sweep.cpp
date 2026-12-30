#include "sweep.hpp"

#include <fmt/format.h>

#include <string>
#include <string_view>

#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql = R"(
CREATE TABLE IF NOT EXISTS main.{0}(
  id INTEGER PRIMARY KEY CHECK (id = 1),
  after_id INTEGER NOT NULL,
  through_id INTEGER NOT NULL))";

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema WHERE type = 'table' AND name = ?1";

constexpr std::string_view kCurrentSql =
    "SELECT max(after_id), max(through_id) FROM main.{0}";

constexpr std::string_view kSaveSql =
    "INSERT OR REPLACE INTO main.{0} VALUES (1, ?1, ?2)";

}  // namespace

Sweep::Sweep(sqlextpp::Sqlite3 db, ConfigId configId)
    : db_(db), config_id_(configId) {}

auto Sweep::Name() const -> std::string {
  return fmt::format("_smolqlite_{}_sweep", config_id_);
}

auto Sweep::Exists() const -> bool {
  const auto name = Name();
  auto exists = db_.Prepare(kExistsSql);
  return exists.Open(name).Step();
}

auto Sweep::Current() const -> Round {
  if (!Exists()) {
    return {};
  }

  auto current = db_.Prepare(fmt::format(kCurrentSql, Name()));
  auto found = current.Open();
  static_cast<void>(found.Step());
  return {.After = found.Int(0), .Through = found.Int(1)};
}

void Sweep::Save(const Round& round) const {
  if (round == Current()) {
    return;
  }

  sqlextpp::Sqlite3{db_}.Exec(fmt::format(kCreateSql, Name()).c_str());
  db_.Prepare(fmt::format(kSaveSql, Name()))
      .Open(round.After, round.Through)
      .Exec();
}

}  // namespace smolqlite::tables
