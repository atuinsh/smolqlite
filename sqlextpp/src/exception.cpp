#include "sqlextpp/exception.hpp"

#include <sqlite3ext.h>

#include <cstddef>
#include <format>
#include <new>
#include <string_view>

#include "sqlextpp/sql3/statement.hpp"

namespace sqlextpp {

namespace exception {

namespace {

constexpr auto StorageClass(int type) noexcept -> std::string_view {
  switch (type) {
    case SQLITE_INTEGER:
      return "INTEGER";
    case SQLITE_FLOAT:
      return "REAL";
    case SQLITE_TEXT:
      return "TEXT";
    case SQLITE_BLOB:
      return "BLOB";
    case SQLITE_NULL:
      return "NULL";
    default:
      return "UNKNOWN";
  }
}

}  // namespace

InvalidIdentifier::InvalidIdentifier(std::string_view reason)
    : Base(std::format("invalid identifier: {}", reason)) {}

WriteInProgress::WriteInProgress(std::string_view function,
                                 const Statement& writer)
    : Base(std::format("cannot invoke {} while a write is in progress ({}); "
                       "call it from its own SELECT",
                       function, writer.Sql())) {}

TypeMismatch::TypeMismatch(int expected, int actual)
    : TypeMismatch(StorageClass(expected), actual) {}

TypeMismatch::TypeMismatch(std::string_view expected, int actual)
    : Base(std::format("expected {}, got {}", expected, StorageClass(actual))) {
}

TypeMismatch::TypeMismatch(std::size_t argument, const TypeMismatch& cause)
    : Base(std::format("argument {}: {}", argument, cause.what())) {}

OutOfRange::OutOfRange(std::size_t argument, const OutOfRange& cause)
    : Base(std::format("argument {}: {}", argument, cause.what())) {}

FunctionRegistration::FunctionRegistration(const char* name, const char* reason)
    : Base(std::format("failed to register {}: {}", name, reason)) {}

Sqlite::Sqlite(sqlite3* db) : Base(sqlite3_errmsg(db)) {}

UnsupportedDbConfig::UnsupportedDbConfig(int option)
    : Base(std::format("sqlite {} does not support db_config option {}",
                       sqlite3_libversion(), option)) {}

}  // namespace exception

void ConsumeSqliteError(sqlite3* db, int err) {
  switch (err) {
    case SQLITE_OK:
      return;
    case SQLITE_NOMEM:
      throw std::bad_alloc{};
    default:
      throw exception::Sqlite{db};
  }
}

}  // namespace sqlextpp
