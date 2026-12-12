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
    sqlextpp::Identifier Column;
    std::string Options;
  };

  struct Ids {
    std::int64_t Id;
    std::int64_t Uid;

    [[nodiscard]] auto operator==(const Ids& other) const -> bool = default;
  };

  explicit Config(sqlextpp::Sqlite3 db);

  Config(sqlextpp::Sqlite3 db, sqlextpp::Identifier schema);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db) -> Config;

  [[nodiscard]] auto Exists() const -> bool;

  [[nodiscard]] auto Find(std::string_view table, std::string_view column) const
      -> std::optional<std::int64_t>;

  [[nodiscard]] auto Options(std::int64_t configId) const
      -> std::optional<std::string>;

  [[nodiscard]] auto Uid(std::int64_t configId) const
      -> std::optional<std::int64_t>;

  [[nodiscard]] auto Insert(std::string_view table, std::string_view column,
                            std::string_view options) -> std::optional<Ids>;

  [[nodiscard]] auto All() const -> std::vector<Entry>;

  [[nodiscard]] auto Uids() const -> std::vector<Ids>;

 private:
  [[nodiscard]] auto HasUids() const -> bool;

  sqlextpp::Sqlite3 db_;
  sqlextpp::Identifier schema_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CONFIG_HPP
