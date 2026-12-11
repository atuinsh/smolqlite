#include "sqlextpp/sql3/context.hpp"

#include <sqlite3ext.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

namespace {

constexpr std::array kUtf16leBom = {std::byte{0xFF}, std::byte{0xFE}};
constexpr std::array kUtf16beBom = {std::byte{0xFE}, std::byte{0xFF}};

[[nodiscard]] auto StartsWithBom(std::span<const std::byte> bytes) noexcept
    -> bool {
  return std::ranges::starts_with(bytes, kUtf16leBom) ||
         std::ranges::starts_with(bytes, kUtf16beBom);
}

}  // namespace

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

void Context::SetResult(const EncodedText& value) noexcept {
  const auto encoding = static_cast<unsigned char>(value.Encoding);
  if (value.Encoding == TextEncoding::kUtf8 || !StartsWithBom(value.Bytes)) {
    const char* const data =
        value.Bytes.empty() ? ""
                            : reinterpret_cast<const char*>(value.Bytes.data());
    sqlite3_result_text64(inner_, data, value.Bytes.size(), SQLITE_TRANSIENT,
                          encoding);
    return;
  }

  const auto& bom =
      value.Encoding == TextEncoding::kUtf16le ? kUtf16leBom : kUtf16beBom;
  const std::size_t size = bom.size() + value.Bytes.size();
  auto* const data = static_cast<char*>(sqlite3_malloc64(size));
  if (data == nullptr) {
    sqlite3_result_error_nomem(inner_);
    return;
  }

  const std::span<std::byte> text{reinterpret_cast<std::byte*>(data), size};
  std::ranges::copy(value.Bytes, std::ranges::copy(bom, text.begin()).out);
  sqlite3_result_text64(inner_, data, size, sqlite3_free, encoding);
}

void Context::SetResult(const Value& value) noexcept {
  sqlite3_result_value(inner_, value.inner_);
}

void Context::SetError(const char* message, int code) noexcept {
  sqlite3_result_error(inner_, message, -1);
  sqlite3_result_error_code(inner_, code);
}

void Context::SetOutOfMemory() noexcept {
  sqlite3_result_error_nomem(inner_);
}

}  // namespace sqlextpp
