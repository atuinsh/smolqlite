#ifndef SQLEXTPP_SQLITE3_HPP
#define SQLEXTPP_SQLITE3_HPP

#include <sqlite3ext.h>

#include <cstdint>
#include <new>
#include <optional>
#include <string_view>

#include "client_data.hpp"
#include "database.hpp"
#include "db_config.hpp"
#include "query.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/trampoline.hpp"
#include "statement.hpp"
#include "string.hpp"

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

struct Identifier;

namespace detail {

constexpr auto TextRepresentation(FunctionFlags flags) noexcept -> int {
  return SQLITE_UTF8 | (flags.Deterministic ? SQLITE_DETERMINISTIC : 0) |
         (flags.Innocuous ? SQLITE_INNOCUOUS : 0) |
         (flags.DirectOnly ? SQLITE_DIRECTONLY : 0);
}

template <Function F>
inline constexpr int kTextRepresentation =
    TextRepresentation(static_cast<FunctionFlags>(F::kFunctionFlags));

}  // namespace detail

struct Sqlite3 {
  [[nodiscard]] constexpr explicit Sqlite3(sqlite3* ptr) noexcept
      : inner_(ptr) {}

  [[nodiscard]] constexpr auto ClientData() noexcept -> struct ClientData {
    return sqlextpp::ClientData{inner_};
  }

  [[nodiscard]] constexpr auto
  Statements() const noexcept -> struct Statements {
    return sqlextpp::Statements{inner_};
  }

  [[nodiscard]] constexpr auto
  Databases() const noexcept -> struct Databases {
    return sqlextpp::Databases{inner_};
  }

  [[nodiscard]] auto
  ActiveWriter() const noexcept -> std::optional<Statement>;

  [[nodiscard]] auto IsAutocommit() const noexcept -> bool;

  [[nodiscard]] auto TotalChanges() const noexcept -> std::int64_t;

  [[nodiscard]] auto DataVersion() const -> unsigned int;

  [[nodiscard]] auto Encoding() const -> TextEncoding;

  void Exec(const char* sql);

  [[nodiscard]] auto TryExec(const char* sql) noexcept -> bool;

  [[nodiscard]] auto Prepare(std::string_view sql) const -> Query;

  [[nodiscard]] auto HasColumn(std::string_view table,
                               const Identifier& column) const -> bool;

  template <typename T>
  [[nodiscard]] constexpr auto DbConfig(DbConfigKey<T> key) const -> T {
    constexpr int kUnchanged = -1;
    return ExchangeDbConfig(key, kUnchanged);
  }

  template <typename T>
  constexpr auto SetDbConfig(DbConfigKey<T> key, T value) -> T {
    return ExchangeDbConfig(key, static_cast<int>(value));
  }

  template <typename T>
  [[nodiscard]] auto TrySetDbConfig(DbConfigKey<T> key, T value) noexcept
      -> bool {
    return sqlite3_db_config(inner_, key.Option, static_cast<int>(value),
                             nullptr) == SQLITE_OK;
  }

  template <Function F>
  constexpr void CreateFunction() {
    switch (sqlite3_create_function_v2(
        inner_, F::kName, static_cast<int>(detail::kArity<F>),
        detail::kTextRepresentation<F>, nullptr, &detail::Trampoline<F>,
        nullptr, nullptr, nullptr)) {
      case SQLITE_OK:
        return;
      case SQLITE_NOMEM:
        throw std::bad_alloc{};
      default:
        throw exception::FunctionRegistration{F::kName, sqlite3_errmsg(inner_)};
    }
  }

  template <Function F>
  [[nodiscard]] constexpr auto DeleteFunction() noexcept -> bool {
    return sqlite3_create_function_v2(
               inner_, F::kName, static_cast<int>(detail::kArity<F>),
               detail::kTextRepresentation<F>, nullptr, nullptr, nullptr,
               nullptr, nullptr) == SQLITE_OK;
  }

 private:
  friend struct TableSchema;

  template <typename T>
  [[nodiscard]] constexpr auto ExchangeDbConfig(DbConfigKey<T> key,
                                                int value) const -> T {
    int current = 0;
    if (sqlite3_db_config(inner_, key.Option, value, &current) != SQLITE_OK) {
      throw exception::UnsupportedDbConfig{key.Option};
    }

    return static_cast<T>(current);
  }

  struct sqlite3* inner_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQLITE3_HPP
