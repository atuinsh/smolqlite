#ifndef SQLEXTPP_SQLITE3_HPP
#define SQLEXTPP_SQLITE3_HPP

#include <sqlite3ext.h>

#include <new>

#include "client_data.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/trampoline.hpp"

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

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
  struct sqlite3* inner_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQLITE3_HPP
