#ifndef SQLITE3_MERGE_HPP
#define SQLITE3_MERGE_HPP

#include <string_view>
#include "sqlextpp/sqlextpp.hpp"

namespace sp {

//struct MergeColumnFxn {
//  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {};
//  constexpr static auto kName = "merge_column";
//
//  void operator()(std::string_view table, std::string_view column,
//                  std::string_view options_json) const;
//};

struct VersionFxn {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = true,
      .Innocuous = true,
  };

  constexpr static auto kName = "merge_version";

  auto operator()() const noexcept -> std::string_view;
};

struct Sql3Pack {
  using Functions = sqlextpp::Functions<VersionFxn>;

  [[nodiscard]] constexpr explicit Sql3Pack(sqlextpp::Sqlite3 /*db*/
                                            ) noexcept {}
};

}  // namespace sp

#endif  // SQLITE3_MERGE_HPP
