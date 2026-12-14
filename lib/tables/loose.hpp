#ifndef SMOLQLITE_TABLES_LOOSE_HPP
#define SMOLQLITE_TABLES_LOOSE_HPP

#include <cstdint>
#include <string>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Loose {
 public:
  Loose(sqlextpp::Sqlite3 db, std::int64_t configId);

  [[nodiscard]] auto Name() const -> std::string;

  [[nodiscard]] auto Exists() const -> bool;

  void Create();

 private:
  sqlextpp::Sqlite3 db_;
  std::int64_t config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_LOOSE_HPP
