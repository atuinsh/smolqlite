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

auto Query::Step() -> bool {
  switch (sqlite3_step(inner_)) {
    case SQLITE_ROW:
      return true;
    case SQLITE_DONE:
      return false;
    case SQLITE_NOMEM:
      throw std::bad_alloc{};
    default:
      throw exception::Sqlite{db_};
  }
}

auto Query::Class(int column) const noexcept -> StorageClass {
  return static_cast<StorageClass>(sqlite3_column_type(inner_, column));
}

auto Query::Text(int column) const -> std::optional<std::string_view> {
  if (Class(column) == StorageClass::kNull) {
    return std::nullopt;
  }

  const unsigned char* const text = sqlite3_column_text(inner_, column);
  if (text == nullptr) {
    throw std::bad_alloc{};
  }

  return std::string_view{
      reinterpret_cast<const char*>(text),
      static_cast<std::size_t>(sqlite3_column_bytes(inner_, column))};
}

auto Query::Int(int column) const noexcept -> std::int64_t {
  return sqlite3_column_int64(inner_, column);
}

auto Query::Blob(int column) const
    -> std::optional<std::span<const std::byte>> {
  if (Class(column) == StorageClass::kNull) {
    return std::nullopt;
  }

  const void* const blob = sqlite3_column_blob(inner_, column);
  const auto size =
      static_cast<std::size_t>(sqlite3_column_bytes(inner_, column));
  if (blob == nullptr && size != 0) {
    throw std::bad_alloc{};
  }

  return std::span{static_cast<const std::byte*>(blob), size};
}

auto Query::Any(int column) const -> std::optional<AnyValue> {
  switch (Class(column)) {
    case StorageClass::kInteger:
      return Int(column);
    case StorageClass::kReal:
      return sqlite3_column_double(inner_, column);
    case StorageClass::kText:
      return Text(column);
    case StorageClass::kBlob:
      return Blob(column);
    case StorageClass::kNull:
      return std::nullopt;
  }

  throw exception::Internal{};
}

auto Rows::Iterator::operator++() -> Iterator& {
  if (!query_->Step()) {
    query_->Reset();
    query_ = nullptr;
  }

  return *this;
}

auto Rows::begin() -> Iterator {
  return ++Iterator{query_};
}

void Query::Reset() noexcept {
  sqlite3_reset(inner_);
  sqlite3_clear_bindings(inner_);
}

void Query::BindInt(int index, std::int64_t value) {
  ConsumeSqliteError(db_, sqlite3_bind_int64(inner_, index, value));
}

void Query::BindDouble(int index, double value) {
  ConsumeSqliteError(db_, sqlite3_bind_double(inner_, index, value));
}

void Query::BindText(int index, std::string_view text) {
  ConsumeSqliteError(
      db_, sqlite3_bind_text64(inner_, index, text.empty() ? "" : text.data(),
                               text.size(), SQLITE_STATIC, SQLITE_UTF8));
}

void Query::BindBlob(int index, std::span<const std::byte> blob) {
  const void* const data =
      blob.empty() ? static_cast<const void*>("") : blob.data();
  ConsumeSqliteError(db_, sqlite3_bind_blob64(inner_, index, data, blob.size(),
                                              SQLITE_STATIC));
}

}  // namespace sqlextpp
