#ifndef SMOLQLITE_TABLES_DEAD_HPP
#define SMOLQLITE_TABLES_DEAD_HPP

#include <cstdint>
#include <string>

#include "chunks.hpp"
#include "config.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Dead {
 public:
  Dead(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, ConfigId configId)
      -> Dead;

  [[nodiscard]] auto Name() const -> std::string;

  void Forget(const sqlextpp::AnyValue& group, Chunks::Range orders);

 private:
  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_DEAD_HPP
