/// Utilities for managing exceptions.
#ifndef SQLEXTPP_EXCEPTION_HPP
#define SQLEXTPP_EXCEPTION_HPP

#include <sqlite3ext.h>

#include <exception>
#include <expected>
#include <format>
#include <functional>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "sqlextpp/sql3/string.hpp"

namespace sqlextpp {

namespace exception {

/// Base error for all sqlextpp errors.
///
/// Users are encouraged to override this.
struct Base : public std::runtime_error {
  template <typename T>
  [[nodiscard]] constexpr explicit Base(const T& msg) noexcept
      : std::runtime_error(msg) {}
};

/// Errors internal to sqlextpp.
struct Internal : public Base {
  [[nodiscard]] constexpr Internal() noexcept
      : Base("unexpected sqlextpp bug") {}
};

/// The sqlite version is too low.
struct OutdatedSqlite : public Base {
  template <typename T>
  [[nodiscard]] constexpr explicit OutdatedSqlite(const T& expected) noexcept
      : Base(
          std::format("sqlite version too low. {} < {}",
                      sqlite3_libversion(),
                      expected))
  {}
};

} // namespace exception

template <typename F>
auto TryExcept(F&& callable, char** pzErrMsg = nullptr) noexcept
    -> std::expected<std::invoke_result_t<F>, int> {
  const auto msg = [&]<typename... Args>(std::format_string<const Args&...> fmt,
                                         const Args&... args) noexcept -> void {
    if (pzErrMsg == nullptr) {
      return;
    }

    try {
      *pzErrMsg = String::Format(fmt, args...).release();
    } catch (...) {
      return;
    }
  };

  try {
    if constexpr (std::is_void_v<std::invoke_result_t<F>>) {
      std::invoke(std::forward<F>(callable));
      return {};
    } else {
      return std::invoke(std::forward<F>(callable));
    }

  } catch (const exception::Internal& err) {
    msg("sqlextpp had an internal error: {}", err.what());
    return std::unexpected{SQLITE_INTERNAL};
  } catch (const exception::Base& err) {
    msg("sqlextpp error: {}", err.what());
    return std::unexpected{SQLITE_ERROR};
  } catch (const std::bad_alloc&) {
    msg("out of memory");
    return std::unexpected{SQLITE_NOMEM};
  } catch (const std::exception& err) {
    msg("{}", err.what());
    return std::unexpected{SQLITE_ERROR};
  } catch (...) {
    msg("unhandled exception. why are you throwing non-exceptions? evil.");
    return std::unexpected{SQLITE_ERROR};
  }
}

}  // namespace sqlextpp

#endif  // SQLEXTPP_EXCEPTION_HPP
