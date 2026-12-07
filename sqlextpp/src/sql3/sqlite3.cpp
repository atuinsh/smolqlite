#include "sqlextpp/sql3/sqlite3.hpp"

#include <sqlite3ext.h>

#include "sqlextpp/exception.hpp"

namespace sqlextpp {

auto Sqlite3::IsAutocommit() const noexcept -> bool {
  return sqlite3_get_autocommit(inner_) != 0;
}

void Sqlite3::Exec(const char* sql) {
  ConsumeSqliteError(inner_,
                     sqlite3_exec(inner_, sql, nullptr, nullptr, nullptr));
}

auto Sqlite3::TryExec(const char* sql) noexcept -> bool {
  return sqlite3_exec(inner_, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

}  // namespace sqlextpp
