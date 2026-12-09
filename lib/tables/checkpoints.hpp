#ifndef SMOLQLITE_TABLES_CHECKPOINTS_HPP
#define SMOLQLITE_TABLES_CHECKPOINTS_HPP

#include <chrono>
#include <cstdint>
#include <string>

#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Checkpoints {
 public:
  Checkpoints(sqlextpp::Sqlite3 db, std::int64_t configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, std::int64_t configId)
      -> Checkpoints;

  [[nodiscard]] auto Name() const -> std::string;

  template <typename Duration>
  void Record(std::chrono::sys_time<Duration> now,
              const sqlextpp::Identifier& table,
              const sqlextpp::Identifier& counter) {
    RecordAt(
        std::chrono::floor<std::chrono::milliseconds>(now.time_since_epoch()),
        table, counter);
  }

  template <typename Duration>
  void Prune(std::chrono::sys_time<Duration> oldestNeeded) {
    PruneBefore(std::chrono::floor<std::chrono::milliseconds>(
        oldestNeeded.time_since_epoch()));
  }

 private:
  void RecordAt(std::chrono::milliseconds sinceEpoch,
                const sqlextpp::Identifier& table,
                const sqlextpp::Identifier& counter);

  void PruneBefore(std::chrono::milliseconds sinceEpoch);

  sqlextpp::Sqlite3 db_;
  std::int64_t config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CHECKPOINTS_HPP
