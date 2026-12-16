#ifndef SMOLQLITE_TABLES_DEAD_HPP
#define SMOLQLITE_TABLES_DEAD_HPP

#include <string>

#include "chunks.hpp"
#include "config.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Dead {
 public:
  Dead(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, ConfigId configId)
      -> Dead;

  [[nodiscard]] auto Name() const -> std::string;

  [[nodiscard]] auto Groups() const -> sqlextpp::Select<sqlextpp::AnyValue>;

  class Writer {
   public:
    explicit Writer(const Dead& table);

    void Forget(const sqlextpp::AnyValue& group, Chunks::Range orders);

   private:
    sqlextpp::Query forget_;
  };

 private:
  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_DEAD_HPP
