#include "sqlextpp/testing/api.hpp"

#include <sqlite3ext.h>

SQLITE_EXTENSION_INIT1

namespace sqlextpp::testing {

auto InitApi(sqlite3* /*db*/, char** /*error*/, const sqlite3_api_routines* api)
    -> int {
  SQLITE_EXTENSION_INIT2(api)
  return SQLITE_OK;
}

}  // namespace sqlextpp::testing
