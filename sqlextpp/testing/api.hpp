#ifndef SQLEXTPP_TESTING_API_HPP
#define SQLEXTPP_TESTING_API_HPP

#include <sqlite3.h>

namespace sqlextpp::testing {

auto InitApi(sqlite3* db, char** error, const sqlite3_api_routines* api) -> int;

}  // namespace sqlextpp::testing

#endif  // SQLEXTPP_TESTING_API_HPP
