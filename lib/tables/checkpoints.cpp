#include "checkpoints.hpp"

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql = R"(
CREATE TABLE main.{0}(
  time_ms INTEGER NOT NULL,
  counter NOT NULL);
CREATE INDEX main.{0}_time
  ON {0}(time_ms);)";

constexpr std::string_view kRecordSql = R"(
WITH newest(counter) AS MATERIALIZED (SELECT max({2}) FROM main.{1})
INSERT INTO main.{0}(time_ms, counter)
SELECT ?1, counter FROM newest WHERE counter IS NOT NULL)";

constexpr std::string_view kNewestCounterSql = R"(
SELECT counter FROM main.{0} WHERE time_ms <= ?1
 ORDER BY time_ms DESC, rowid DESC LIMIT 1)";

constexpr std::string_view kPruneSql = R"(
DELETE FROM main.{0}
WHERE time_ms < (SELECT max(time_ms) FROM main.{0} WHERE time_ms <= ?1))";

}  // namespace

Checkpoints::Checkpoints(sqlextpp::Sqlite3 db, std::int64_t configId)
    : db_(db), config_id_(configId) {}

auto Checkpoints::Create(sqlextpp::Sqlite3 db, std::int64_t configId)
    -> Checkpoints {
  const Checkpoints table{db, configId};
  db.Exec(std::format(kCreateSql, table.Name()).c_str());
  return table;
}

auto Checkpoints::Name() const -> std::string {
  return std::format("_smolqlite_{}_checkpoints", config_id_);
}

void Checkpoints::RecordAt(std::chrono::milliseconds sinceEpoch,
                           const sqlextpp::Identifier& table,
                           const sqlextpp::Identifier& counter) {
  auto record = db_.Prepare(
      std::format(kRecordSql, Name(), table.Quoted(), counter.Quoted()));
  static_cast<void>(
      record.Bind(static_cast<std::int64_t>(sinceEpoch.count())).Step());
}

auto Checkpoints::NewestCounter(std::chrono::milliseconds sinceEpoch) const
    -> std::optional<sqlextpp::OwnedValue> {
  auto newest = db_.Prepare(std::format(kNewestCounterSql, Name()));
  if (!newest.Bind(static_cast<std::int64_t>(sinceEpoch.count())).Step()) {
    return std::nullopt;
  }

  return newest.Any(0).transform(
      [](const sqlextpp::AnyValue& counter) -> sqlextpp::OwnedValue {
        return sqlextpp::OwnedValue{counter};
      });
}

void Checkpoints::PruneBefore(std::chrono::milliseconds sinceEpoch) {
  auto prune = db_.Prepare(std::format(kPruneSql, Name()));
  static_cast<void>(
      prune.Bind(static_cast<std::int64_t>(sinceEpoch.count())).Step());
}

}  // namespace smolqlite::tables
