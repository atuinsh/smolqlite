#ifndef SQLEXTPP_CONTEXT_HPP
#define SQLEXTPP_CONTEXT_HPP

#include <sqlite3ext.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

#include "sqlextpp/sql3/aux_data.hpp"
#include "sqlextpp/sql3/encoded_text.hpp"
#include "sqlextpp/sql3/value.hpp"

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

struct Sqlite3;

namespace detail {

template <typename F>
void Trampoline(sqlite3_context* ctx, int argc, sqlite3_value** argv) noexcept;

}  // namespace detail

struct Context {
 public:
  [[nodiscard]] auto Db() noexcept -> Sqlite3;

  [[nodiscard]] constexpr auto AuxData() noexcept -> sqlextpp::AuxData {
    return sqlextpp::AuxData{inner_};
  }

 private:
  template <typename F>
  friend void detail::Trampoline(sqlite3_context* ctx, int argc,
                                 sqlite3_value** argv) noexcept;

  constexpr explicit Context(sqlite3_context* inner) noexcept : inner_(inner) {}

  void SetResult(std::int64_t value) noexcept;
  void SetResult(double value) noexcept;
  void SetResult(std::string_view value) noexcept;
  void SetResult(std::span<const std::byte> value) noexcept;
  void SetResult(const EncodedText& value) noexcept;
  void SetResult(const Value& value) noexcept;

  template <typename... Ts>
  void SetResult(const std::variant<Ts...>& value) {
    std::visit(
        [this](const auto& alternative) -> void {
          this->SetResult(alternative);
        },
        value);
  }

  template <typename T>
  void SetResult(const std::optional<T>& value) noexcept(
      noexcept(SetResult(std::declval<const T&>()))) {
    if (!value) {
      sqlite3_result_null(inner_);
      return;
    }

    SetResult(*value);
  }

  void SetError(const char* message, int code = SQLITE_ERROR) noexcept;
  void SetOutOfMemory() noexcept;

  sqlite3_context* inner_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_CONTEXT_HPP
