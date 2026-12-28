#ifndef SMOLQLITE_TABLES_CHECKPOINTS_HPP
#define SMOLQLITE_TABLES_CHECKPOINTS_HPP

#include <chrono>
#include <optional>
#include <string>

#include "config.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {
struct Identifier;
}  // namespace sqlextpp

namespace smolqlite::tables {

class Checkpoints {
 public:
  struct Checkpoint {
    std::chrono::sys_time<std::chrono::milliseconds> Time;
    sqlextpp::OwnedValue Counter;

    [[nodiscard]] friend auto operator==(const Checkpoint&, const Checkpoint&)
        -> bool = default;
  };

  Checkpoints(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, ConfigId configId)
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

  /// Lower every checkpoint's counter to the table's largest, so that the
  /// counters of new rows are past every checkpoint even after the newest rows
  /// were deleted.
  void Clamp(const sqlextpp::Identifier& table,
             const sqlextpp::Identifier& counter);

  /// Forget every checkpoint once the table has no rows, since new rows can
  /// take any counter.
  void ForgetIfEmpty(const sqlextpp::Identifier& table);

  template <typename Duration>
  [[nodiscard]] auto NewestAt(std::chrono::sys_time<Duration> time) const
      -> std::optional<Checkpoint> {
    return Newest(
        std::chrono::floor<std::chrono::milliseconds>(time.time_since_epoch()));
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

  [[nodiscard]] auto Newest(std::chrono::milliseconds sinceEpoch) const
      -> std::optional<Checkpoint>;

  void PruneBefore(std::chrono::milliseconds sinceEpoch);

  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CHECKPOINTS_HPP
