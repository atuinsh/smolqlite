#ifndef SQLITE_MERGE_FXNS_SERVICE_HPP
#define SQLITE_MERGE_FXNS_SERVICE_HPP

#include <cstdint>
#include <string_view>
#include "sqlextpp/functions.hpp"

namespace sqlmerg::fxns {

struct Service {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {};

  constexpr static auto kName = "merge_service";

  void operator()(std::uint16_t timeoutMs) const;
};

}  // namespace sqlmerg::fxns

#endif  // SQLITE_MERGE_FXNS_SERVICE_HPP
