#include "sqlextpp/sql3/query.hpp"

#include <sqlite3ext.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "sqlextpp/exception.hpp"

namespace sqlextpp {

Query::Query(sqlite3* db, std::string_view sql) : db_(db) {
  if (!std::in_range<int>(sql.size())) {
    throw std::length_error{"SQL longer than INT_MAX bytes"};
  }

  ConsumeSqliteError(
      db_, sqlite3_prepare_v3(db_, sql.data(), static_cast<int>(sql.size()), 0,
                              &inner_, nullptr));
}

Query::~Query() {
  sqlite3_finalize(inner_);
}

void Query::Claim(std::size_t values) {
  if (open_) {
    throw exception::CursorOpen{};
  }

  if (const int parameters = sqlite3_bind_parameter_count(inner_);
      std::cmp_not_equal(parameters, values)) {
    throw exception::ParameterCount{parameters, values};
  }

  open_ = true;
}

void Query::BindInt(int index, std::int64_t value) {
  ConsumeSqliteError(db_, sqlite3_bind_int64(inner_, index, value));
}

void Query::BindDouble(int index, double value) {
  ConsumeSqliteError(db_, sqlite3_bind_double(inner_, index, value));
}

void Query::BindText(int index, std::string_view text) {
  borrowed_ = true;
  ConsumeSqliteError(
      db_, sqlite3_bind_text64(inner_, index, text.empty() ? "" : text.data(),
                               text.size(), SQLITE_STATIC, SQLITE_UTF8));
}

void Query::BindBlob(int index, std::span<const std::byte> blob) {
  borrowed_ = true;
  const void* const data =
      blob.empty() ? static_cast<const void*>("") : blob.data();
  ConsumeSqliteError(db_, sqlite3_bind_blob64(inner_, index, data, blob.size(),
                                              SQLITE_STATIC));
}

Cursor::Cursor(Cursor&& other) noexcept
    : query_(std::exchange(other.query_, nullptr)) {}

auto Cursor::operator=(Cursor&& other) noexcept -> Cursor& {
  if (this != &other) {
    Close();
    query_ = std::exchange(other.query_, nullptr);
  }

  return *this;
}

Cursor::~Cursor() {
  Close();
}

void Cursor::Close() noexcept {
  if (query_ == nullptr) {
    return;
  }

  sqlite3_reset(query_->inner_);
  // Reset retains SQLITE_STATIC bindings. Rebind to NULL before the borrowed
  // bytes expire. sqlite3_clear_bindings can invalidate a reusable query plan.
  if (query_->borrowed_) {
    for (int index = sqlite3_bind_parameter_count(query_->inner_); index > 0;
         --index) {
      sqlite3_bind_null(query_->inner_, index);
    }
    query_->borrowed_ = false;
  }
  query_->open_ = false;
  query_ = nullptr;
}

auto Cursor::Step() -> bool {
  switch (sqlite3_step(query_->inner_)) {
    case SQLITE_ROW:
      return true;
    case SQLITE_DONE:
      return false;
    case SQLITE_NOMEM:
      throw std::bad_alloc{};
    default:
      throw exception::Sqlite{query_->db_};
  }
}

void Cursor::Exec() {
  while (Step()) {}
}

auto Cursor::Iterator::operator++() -> Iterator& {
  if (!cursor_->Step()) {
    cursor_ = nullptr;
  }

  return *this;
}

auto Cursor::begin() -> Iterator {
  return ++Iterator{this};
}

auto Cursor::Class(int column) const noexcept -> StorageClass {
  return static_cast<StorageClass>(sqlite3_column_type(query_->inner_, column));
}

auto Cursor::Text(int column) const -> std::optional<std::string_view> {
  if (Class(column) == StorageClass::kNull) {
    return std::nullopt;
  }

  const unsigned char* const text = sqlite3_column_text(query_->inner_, column);
  if (text == nullptr) {
    throw std::bad_alloc{};
  }

  return std::string_view{
      reinterpret_cast<const char*>(text),
      static_cast<std::size_t>(sqlite3_column_bytes(query_->inner_, column))};
}

auto Cursor::Int(int column) const noexcept -> std::int64_t {
  return sqlite3_column_int64(query_->inner_, column);
}

auto Cursor::Blob(int column) const
    -> std::optional<std::span<const std::byte>> {
  if (Class(column) == StorageClass::kNull) {
    return std::nullopt;
  }

  const void* const blob = sqlite3_column_blob(query_->inner_, column);
  const auto size =
      static_cast<std::size_t>(sqlite3_column_bytes(query_->inner_, column));
  if (blob == nullptr && size != 0) {
    throw std::bad_alloc{};
  }

  return std::span{static_cast<const std::byte*>(blob), size};
}

auto Cursor::Any(int column) const -> std::optional<AnyValue> {
  switch (Class(column)) {
    case StorageClass::kInteger:
      return Int(column);
    case StorageClass::kReal:
      return sqlite3_column_double(query_->inner_, column);
    case StorageClass::kText:
      return Text(column);
    case StorageClass::kBlob:
      return Blob(column);
    case StorageClass::kNull:
      return std::nullopt;
  }

  throw exception::Internal{};
}

}  // namespace sqlextpp
