#ifndef SQLEXTPP_CONTEXT_HPP
#define SQLEXTPP_CONTEXT_HPP

#include <sqlite3ext.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

namespace detail {

template <typename F>
void Trampoline(sqlite3_context* ctx, int argc, sqlite3_value** argv) noexcept;

}  // namespace detail

struct Context {
 private:
  template <typename F>
  friend void detail::Trampoline(sqlite3_context* ctx, int argc,
                                 sqlite3_value** argv) noexcept;

  constexpr explicit Context(sqlite3_context* inner) noexcept : inner_(inner) {}

  void SetResult(std::int64_t value) noexcept {
    sqlite3_result_int64(inner_, value);
  }

  void SetResult(double value) noexcept {
    sqlite3_result_double(inner_, value);
  }

  void SetResult(std::string_view value) noexcept {
    sqlite3_result_text64(inner_, value.empty() ? "" : value.data(),
                          value.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
  }

  void SetResult(std::span<const std::byte> value) noexcept {
    const void* const data =
        value.empty() ? static_cast<const void*>("") : value.data();
    sqlite3_result_blob64(inner_, data, value.size(), SQLITE_TRANSIENT);
  }

  template <typename T>
  void SetResult(const std::optional<T>& value) noexcept {
    if (!value) {
      sqlite3_result_null(inner_);
      return;
    }

    SetResult(*value);
  }

  void SetError(const char* message) noexcept {
    sqlite3_result_error(inner_, message, -1);
  }

  void SetOutOfMemory() noexcept { sqlite3_result_error_nomem(inner_); }

  sqlite3_context* inner_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_CONTEXT_HPP
