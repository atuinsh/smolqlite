#ifndef SMOLQLITE_TABLES_SWEEP_HPP
#define SMOLQLITE_TABLES_SWEEP_HPP

#include <cstdint>
#include <string>

#include "config.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

/// How far the passes got in checking chunks for lost rows.
class Sweep {
 public:
  Sweep(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] auto Name() const -> std::string;

  /// The chunks that a round still has to check. The round ends at the chunk
  /// that was the newest one when it began, so new chunks can't prolong it.
  struct Round {
    std::int64_t After = 0;
    std::int64_t Through = 0;

    [[nodiscard]] friend auto operator==(const Round&, const Round&)
        -> bool = default;
  };

  /// The unfinished round, or an empty one if the last round finished.
  [[nodiscard]] auto Current() const -> Round;

  void Save(const Round& round) const;

 private:
  [[nodiscard]] auto Exists() const -> bool;

  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_SWEEP_HPP
