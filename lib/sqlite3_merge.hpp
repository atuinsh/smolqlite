#ifndef SQLITE3_MERGE_HPP
#define SQLITE3_MERGE_HPP

#include "sqlextpp/sqlextpp.hpp"

namespace sp {

struct MergeFunctionColumn {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {};
  constexpr static auto kSqlName = "merge_column";

  auto operator()() {
  }
};

struct Sql3Pack {
  using Functions = sqlextpp::Functions<MergeFunctionColumn>;

  [[nodiscard]] explicit Sql3Pack(sqlextpp::Sqlite3);
};

}  // namespace sp

#endif  // SQLITE3_MERGE_HPP
