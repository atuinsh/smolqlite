#include "sqlextpp/exception.hpp"

#include <sqlite3ext.h>

#include <cstddef>
#include <format>
#include <new>
#include <string>
#include <string_view>

#include "sqlextpp/sql3/statement.hpp"
#include "sqlextpp/sql3/storage_class.hpp"

namespace sqlextpp {

namespace exception {

namespace {

constexpr auto Name(StorageClass type) noexcept -> std::string_view {
  switch (type) {
    case StorageClass::kInteger:
      return "INTEGER";
    case StorageClass::kReal:
      return "REAL";
    case StorageClass::kText:
      return "TEXT";
    case StorageClass::kBlob:
      return "BLOB";
    case StorageClass::kNull:
      return "NULL";
  }

  return "UNKNOWN";
}

}  // namespace

InvalidIdentifier::InvalidIdentifier(std::string_view reason)
    : Base(std::format("invalid identifier: {}", reason)) {}

WriteInProgress::WriteInProgress(std::string_view function,
                                 const Statement& writer)
    : Base(std::format("cannot invoke {} while a write is in progress ({}); "
                       "call it from its own SELECT",
                       function, writer.Sql())) {}

AttachedDb::AttachedDb(std::string_view function)
    : Base(std::format("cannot invoke {} when another database is attached; "
                       "detach every attached database first",
                       function)) {}

TypeMismatch::TypeMismatch(StorageClass expected, StorageClass actual)
    : TypeMismatch(Name(expected), actual) {}

TypeMismatch::TypeMismatch(std::string_view expected, StorageClass actual)
    : Base(std::format("expected {}, got {}", expected, Name(actual))) {}

TypeMismatch::TypeMismatch(std::size_t argument, const TypeMismatch& cause)
    : Base(std::format("argument {}: {}", argument, cause.what())) {}

OutOfRange::OutOfRange(std::size_t argument, const OutOfRange& cause)
    : Base(std::format("argument {}: {}", argument, cause.what())) {}

FunctionRegistration::FunctionRegistration(const char* name, const char* reason)
    : Base(std::format("failed to register {}: {}", name, reason)) {}

Sqlite::Sqlite(sqlite3* db)
    : Base(sqlite3_errmsg(db)), code_(sqlite3_extended_errcode(db)) {}

ParameterCount::ParameterCount(int parameters, std::size_t values)
    : Base(std::format("query takes {} parameters, opened with {} values",
                       parameters, values)) {}

CursorOpen::CursorOpen()
    : Base("query opened while a cursor of it is still open") {}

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
