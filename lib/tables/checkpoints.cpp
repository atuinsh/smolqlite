#include "checkpoints.hpp"

#include <fmt/format.h>

#include <chrono>
#include <cstdint>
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

// A checkpoint says that every row up to its counter existed at its time. Once
// the newest rows are deleted, new rows take counters that such a checkpoint
// covers, so it only covers the counters still in the table.
constexpr std::string_view kClampSql = R"(
WITH newest(counter) AS MATERIALIZED (SELECT max({2}) FROM main.{1})
UPDATE main.{0} SET counter = (SELECT counter FROM newest)
 WHERE counter > (SELECT counter FROM newest))";

constexpr std::string_view kForgetIfEmptySql = R"(
DELETE FROM main.{0} WHERE NOT EXISTS (SELECT 1 FROM main.{1}))";

constexpr std::string_view kNewestSql = R"(
SELECT time_ms, counter FROM main.{0} WHERE time_ms <= ?1
 ORDER BY time_ms DESC, rowid DESC LIMIT 1)";

constexpr std::string_view kPruneSql = R"(
DELETE FROM main.{0}
WHERE time_ms < (SELECT max(time_ms) FROM main.{0} WHERE time_ms <= ?1))";

}  // namespace

Checkpoints::Checkpoints(sqlextpp::Sqlite3 db, ConfigId configId)
    : db_(db), config_id_(configId) {}

auto Checkpoints::Create(sqlextpp::Sqlite3 db, ConfigId configId)
    -> Checkpoints {
  const Checkpoints table{db, configId};
  db.Exec(fmt::format(kCreateSql, table.Name()).c_str());
  return table;
}

auto Checkpoints::Name() const -> std::string {
  return fmt::format("_smolqlite_{}_checkpoints", config_id_);
}

void Checkpoints::RecordAt(std::chrono::milliseconds sinceEpoch,
                           const sqlextpp::Identifier& table,
                           const sqlextpp::Identifier& counter) {
  auto record = db_.Prepare(
      fmt::format(kRecordSql, Name(), table.Quoted(), counter.Quoted()));
  record.Open(static_cast<std::int64_t>(sinceEpoch.count())).Exec();
}

void Checkpoints::Clamp(const sqlextpp::Identifier& table,
                        const sqlextpp::Identifier& counter) {
  auto clamp = db_.Prepare(
      fmt::format(kClampSql, Name(), table.Quoted(), counter.Quoted()));
  clamp.Open().Exec();
}

void Checkpoints::ForgetIfEmpty(const sqlextpp::Identifier& table) {
  auto forget =
      db_.Prepare(fmt::format(kForgetIfEmptySql, Name(), table.Quoted()));
  forget.Open().Exec();
}

auto Checkpoints::Newest(std::chrono::milliseconds sinceEpoch) const
    -> std::optional<Checkpoint> {
  auto newest = db_.Prepare(fmt::format(kNewestSql, Name()));
  auto found = newest.Open(static_cast<std::int64_t>(sinceEpoch.count()));
  if (!found.Step()) {
    return std::nullopt;
  }

  const std::chrono::sys_time<std::chrono::milliseconds> time{
      std::chrono::milliseconds{found.Int(0)}};
  return found.Any(1).transform(
      [time](const sqlextpp::AnyValue& counter) -> Checkpoint {
        return {.Time = time, .Counter = sqlextpp::OwnedValue{counter}};
      });
}

void Checkpoints::PruneBefore(std::chrono::milliseconds sinceEpoch) {
  auto prune = db_.Prepare(fmt::format(kPruneSql, Name()));
  prune.Open(static_cast<std::int64_t>(sinceEpoch.count())).Exec();
}

}  // namespace smolqlite::tables
