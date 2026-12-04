#ifndef SQLEXTPP_MACROS_HPP
#define SQLEXTPP_MACROS_HPP

#include <sqlite3.h>
#include <algorithm>
#include <exception>
#include <expected>
#include <new>
#include <stdexcept>
#include "sqlite3.hpp"
#include "extension.hpp"

#ifdef _WIN32
#define SQLEXTPP_EXPORT __declspec(dllexport)
#else
#define SQLEXTPP_EXPORT
#endif

namespace sqlextpp {

template <Extension E>
auto Init(
  sqlite3* pDb,
  char** pzErrMsg,
  const sqlite3_api_routines* pApi,
) -> std::expected<E, int> {
  sqlextpp::Sqlite3 database{pDb};
  try {
    return E{database};
  } catch (const std::bad_alloc& err) {
    return std::unexpected{SQLITE_NOMEM};
  } catch (const std::exception& err) {
    return std::unexpected{SQLITE_ERROR};
  } catch (...) {
    return std::unexpected{SQLITE_ERROR};
  }
}

} // namespace sqlextpp

#define SQLEXTPP(name, impl)                           \
namespace {                                            \
  impl gExtension;                                     \
}                                                      \
                                                       \
SQLEXTPP_EXPORT extern "C" auto sqlite3_##name##_init( \
  sqlite3* db,                                         \
  char** pzErrMsg,                                     \
  const sqlite3_api_routines *pApi                     \
) -> int {                                             \
  return Init<Impl>(db, pzErrMsg, pApi);               \
}

#endif // SQLEXTPP_MACROS_HPP
