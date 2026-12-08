#include "sqlextpp/sql3/context.hpp"

#include <sqlite3ext.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

#include "sqlextpp/sql3/any_value.hpp"

#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

auto Context::Db() noexcept -> Sqlite3 {
  return Sqlite3{sqlite3_context_db_handle(inner_)};
}

void Context::SetResult(std::int64_t value) noexcept {
  sqlite3_result_int64(inner_, value);
}

void Context::SetResult(double value) noexcept {
  sqlite3_result_double(inner_, value);
}

void Context::SetResult(std::string_view value) noexcept {
  sqlite3_result_text64(inner_, value.empty() ? "" : value.data(), value.size(),
                        SQLITE_TRANSIENT, SQLITE_UTF8);
}

void Context::SetResult(std::span<const std::byte> value) noexcept {
  const void* const data =
      value.empty() ? static_cast<const void*>("") : value.data();
  sqlite3_result_blob64(inner_, data, value.size(), SQLITE_TRANSIENT);
}

void Context::SetResult(const AnyValue& value) {
  std::visit(
      [this](const auto& alternative) -> void { SetResult(alternative); },
      value);
}

void Context::SetError(const char* message) noexcept {
  sqlite3_result_error(inner_, message, -1);
}

void Context::SetOutOfMemory() noexcept {
  sqlite3_result_error_nomem(inner_);
}

}  // namespace sqlextpp
