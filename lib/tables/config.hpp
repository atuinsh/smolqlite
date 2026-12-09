#ifndef SMOLQLITE_TABLES_CONFIG_HPP
#define SMOLQLITE_TABLES_CONFIG_HPP

#include <cstdint>
#include <optional>
#include <string_view>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Config {
 public:
  explicit Config(sqlextpp::Sqlite3 db);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db) -> Config;

  [[nodiscard]] auto Find(std::string_view table, std::string_view column) const
      -> std::optional<std::int64_t>;

  [[nodiscard]] auto Insert(std::string_view table, std::string_view column,
                            std::string_view options)
      -> std::optional<std::int64_t>;

 private:
  sqlextpp::Sqlite3 db_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CONFIG_HPP
