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

  /// The last chunk checked, or 0 to start over.
  [[nodiscard]] auto Position() const -> std::int64_t;

  void MoveTo(std::int64_t chunkId) const;

 private:
  [[nodiscard]] auto Exists() const -> bool;

  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_SWEEP_HPP
