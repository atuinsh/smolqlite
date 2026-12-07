#include "sqlextpp/macros.hpp"

#include <sqlite3ext.h>

#include "sqlextpp/exception.hpp"

namespace sqlextpp::detail {

void AssertSqliteVersion() {
  constexpr int kMinimumVersion = 3044000;
  constexpr const char* kMinimumVersionStr = "3.44.0";

  if (sqlite3_libversion_number() < kMinimumVersion) {
    throw exception::OutdatedSqlite{kMinimumVersionStr};
  }
}

}  // namespace sqlextpp::detail
