#ifndef SQLEXTPP_MACROS_HPP
#define SQLEXTPP_MACROS_HPP

#include <sqlite3ext.h>

#include <cstddef>
#include <expected>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/extension.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

SQLITE_EXTENSION_INIT3

#ifdef _WIN32
#define SQLEXTPP_EXPORT __declspec(dllexport)
#else
#define SQLEXTPP_EXPORT
#endif

namespace sqlextpp::detail {

constexpr void AssertSqliteVersion() {
  constexpr int kMinimumVersion = 3044000;
  constexpr const char* kMinimumVersionStr = "3.44.0";

  if (sqlite3_libversion_number() < kMinimumVersion) {
    throw exception::OutdatedSqlite{kMinimumVersionStr};
  }
}

template <Function... Fs>
void CreateFunctions(Sqlite3 database, Functions<Fs...> /*functions*/) {
  std::size_t created = 0;
  try {
    (..., (database.CreateFunction<Fs>(), ++created));
  } catch (...) {
    std::size_t index = 0;
    (..., (index++ < created ? static_cast<void>(database.DeleteFunction<Fs>())
                             : void()));
    throw;
  }
}

template <Extension E>
auto Init(sqlite3* pDb, char** pzErrMsg, const sqlite3_api_routines* pApi,
          const char* extName) -> std::expected<void, int> {
  SQLITE_EXTENSION_INIT2(pApi)

  return TryExcept(
      [&] -> void {
        AssertSqliteVersion();
        sqlextpp::Sqlite3 database{pDb};

        const bool inserted =
            database.ClientData().TryEmplace<E>(extName, database).second;
        if (!inserted) {
          return;
        }

        try {
          CreateFunctions(database, typename E::Functions{});
        } catch (...) {
          database.ClientData().Erase(extName);
          throw;
        }
      },
      pzErrMsg);
}

}  // namespace sqlextpp::detail

#define SQLEXTPP(name, impl)                                                   \
  extern "C" SQLEXTPP_EXPORT auto sqlite3_##name##_init(                       \
      sqlite3* db, char** pzErrMsg, const sqlite3_api_routines* pApi) -> int { \
    auto is_ok = sqlextpp::detail::Init<impl>(db, pzErrMsg, pApi, #name);      \
    return is_ok ? SQLITE_OK : is_ok.error();                                  \
  }

#endif  // SQLEXTPP_MACROS_HPP
