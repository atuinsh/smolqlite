#ifndef SMOLQLITE_HPP
#define SMOLQLITE_HPP

#include "fxns/fxns.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite {

struct Extension {
  using Functions = Functions;

  [[nodiscard]] constexpr explicit Extension(sqlextpp::Sqlite3 /*db*/
                                             ) noexcept {}
};

}  // namespace smolqlite

#endif  // SMOLQLITE_HPP
