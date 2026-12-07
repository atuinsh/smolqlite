#ifndef SQLITE_MERGE_FXNS_VERSION_HPP
#define SQLITE_MERGE_FXNS_VERSION_HPP

#include <string_view>
#include "sqlextpp/functions.hpp"

namespace sqlmerg::fxns {

struct Version {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = true,
      .Innocuous = true,
  };

  constexpr static auto kName = "merge_version";

  auto operator()() const noexcept -> std::string_view;
};

}  // namespace sqlmerg::fxns

#endif  // SQLITE_MERGE_FXNS_VERSION_HPP
