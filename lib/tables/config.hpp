#ifndef SMOLQLITE_TABLES_CONFIG_HPP
#define SMOLQLITE_TABLES_CONFIG_HPP

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite {

class ConfigId {
 public:
  [[nodiscard]] constexpr explicit ConfigId(std::int64_t value) noexcept
      : value_(value) {}

  [[nodiscard]] constexpr auto Value() const noexcept -> std::int64_t {
    return value_;
  }

  [[nodiscard]] friend constexpr auto operator==(ConfigId, ConfigId) noexcept
      -> bool = default;

 private:
  std::int64_t value_;
};

class ConfigUid {
 public:
  [[nodiscard]] constexpr explicit ConfigUid(std::int64_t value) noexcept
      : value_(value) {}

  [[nodiscard]] constexpr auto Value() const noexcept -> std::int64_t {
    return value_;
  }

  [[nodiscard]] friend constexpr auto operator==(ConfigUid, ConfigUid) noexcept
      -> bool = default;

 private:
  std::int64_t value_;
};

}  // namespace smolqlite

template <>
struct std::hash<smolqlite::ConfigId> {
  [[nodiscard]] auto operator()(smolqlite::ConfigId configId) const noexcept
      -> std::size_t {
    return std::hash<std::int64_t>{}(configId.Value());
  }
};

template <>
struct std::formatter<smolqlite::ConfigId> : std::formatter<std::int64_t> {
  constexpr auto format(smolqlite::ConfigId configId, auto& ctx) const {
    return std::formatter<std::int64_t>::format(configId.Value(), ctx);
  }
};

template <>
struct std::formatter<smolqlite::ConfigUid> : std::formatter<std::int64_t> {
  constexpr auto format(smolqlite::ConfigUid configUid, auto& ctx) const {
    return std::formatter<std::int64_t>::format(configUid.Value(), ctx);
  }
};

namespace smolqlite::tables {

class Config {
 public:
  struct Entry {
    ConfigId Id;
    sqlextpp::Identifier Table;
    sqlextpp::Identifier Column;
    sqlextpp::Identifier Inline;
    std::string Options;
  };

  struct Ids {
    ConfigId Id;
    ConfigUid Uid;

    [[nodiscard]] auto operator==(const Ids& other) const -> bool = default;
  };

  explicit Config(sqlextpp::Sqlite3 db);

  Config(sqlextpp::Sqlite3 db, sqlextpp::Identifier schema);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db) -> Config;

  [[nodiscard]] auto Exists() const -> bool;

  [[nodiscard]] auto Find(std::string_view table, std::string_view column) const
      -> std::optional<ConfigId>;

  [[nodiscard]] auto Options(ConfigId configId) const
      -> std::optional<std::string>;

  [[nodiscard]] auto Uid(ConfigId configId) const -> std::optional<ConfigUid>;

  [[nodiscard]] auto Insert(std::string_view table, std::string_view column,
                            std::string_view inlineColumn,
                            std::string_view options) -> std::optional<Ids>;

  void Update(const Entry& entry);

  [[nodiscard]] auto All() const -> std::vector<Entry>;

  [[nodiscard]] auto Holds(const Ids& ids) const -> bool;

 private:
  sqlextpp::Sqlite3 db_;
  sqlextpp::Identifier schema_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CONFIG_HPP
