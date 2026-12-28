#ifndef SMOLQLITE_TABLES_CONFIG_HPP
#define SMOLQLITE_TABLES_CONFIG_HPP

#include <fmt/format.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sqlextpp/exception.hpp"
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

}  // namespace smolqlite

template <>
struct std::hash<smolqlite::ConfigId> {
  [[nodiscard]] auto operator()(smolqlite::ConfigId configId) const noexcept
      -> std::size_t {
    return std::hash<std::int64_t>{}(configId.Value());
  }
};

template <>
struct fmt::formatter<smolqlite::ConfigId> : fmt::formatter<std::int64_t> {
  constexpr auto format(smolqlite::ConfigId configId, auto& ctx) const {
    return fmt::formatter<std::int64_t>::format(configId.Value(), ctx);
  }
};

namespace smolqlite::tables {

struct NewerFormat final : public sqlextpp::exception::Base {
  [[nodiscard]] NewerFormat(ConfigId config, std::int64_t format);
};

class Config {
 public:
  static constexpr std::int64_t kFormat = 1;

  struct Entry {
    ConfigId Id;
    sqlextpp::Identifier Table;
    sqlextpp::Identifier Column;
    sqlextpp::Identifier Inline;
    std::string Options;
  };

  explicit Config(sqlextpp::Sqlite3 db);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db) -> Config;

  [[nodiscard]] auto Exists() const -> bool;

  void RequireKnownFormat(ConfigId configId) const;

  void RequireKnownFormats() const;

  [[nodiscard]] auto Find(std::string_view table, std::string_view column) const
      -> std::optional<ConfigId>;

  [[nodiscard]] auto Options(ConfigId configId) const
      -> std::optional<std::string>;

  [[nodiscard]] auto Insert(std::string_view table, std::string_view column,
                            std::string_view inlineColumn,
                            std::string_view options)
      -> std::optional<ConfigId>;

  void Update(const Entry& entry);

  [[nodiscard]] auto All() const -> std::vector<Entry>;

 private:
  sqlextpp::Sqlite3 db_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CONFIG_HPP
