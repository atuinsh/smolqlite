#ifndef SQLITE3_MERGE_HPP
#define SQLITE3_MERGE_HPP

#include "sqlextpp/sqlite3.hpp"
namespace sp {

struct Sql3Pack {
  [[nodiscard]] explicit Sql3Pack(sqlextpp::Sqlite3);
};

}  // namespace sp

#endif  // SQLITE3_MERGE_HPP
