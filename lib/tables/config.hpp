#ifndef SMOLQLITE_TABLES_CONFIG_HPP
#define SMOLQLITE_TABLES_CONFIG_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Config {
 public:
  struct Entry {
    std::int64_t Id;
    sqlextpp::Identifier Table;
    sqlextpp::Identifier Inline;
    sqlextpp::Identifier Group;
    sqlextpp::Identifier Order;
    std::string Options;
  };

  explicit Config(sqlextpp::Sqlite3 db);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db) -> Config;

  [[nodiscard]] auto Exists() const -> bool;

  [[nodiscard]] auto Find(std::string_view table, std::string_view column) const
      -> std::optional<std::int64_t>;

  [[nodiscard]] auto Options(std::int64_t configId) const
      -> std::optional<std::string>;

  [[nodiscard]] auto Insert(std::string_view table, std::string_view column,
                            std::string_view options)
      -> std::optional<std::int64_t>;

  [[nodiscard]] auto Live() const -> std::vector<Entry>;

 private:
  sqlextpp::Sqlite3 db_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CONFIG_HPP
