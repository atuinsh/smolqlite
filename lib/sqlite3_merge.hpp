#ifndef SQLITE3_MERGE_HPP
#define SQLITE3_MERGE_HPP

#include "fxns/fxns.hpp"

namespace sqlmerg {

struct Sql3Pack {
  using Functions = Functions;

  [[nodiscard]] constexpr explicit Sql3Pack(sqlextpp::Sqlite3 /*db*/
                                            ) noexcept {}
};

}  // namespace sqlmerg

#endif  // SQLITE3_MERGE_HPP
