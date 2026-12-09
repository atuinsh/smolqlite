#ifndef SMOLQLITE_TABLES_DEAD_HPP
#define SMOLQLITE_TABLES_DEAD_HPP

#include <cstdint>
#include <string>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Dead {
 public:
  Dead(sqlextpp::Sqlite3 db, std::int64_t configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, std::int64_t configId)
      -> Dead;

  [[nodiscard]] auto Name() const -> std::string;

 private:
  sqlextpp::Sqlite3 db_;
  std::int64_t config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_DEAD_HPP
