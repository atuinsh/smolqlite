#ifndef SMOLQLITE_FXNS_SERVICE_HPP
#define SMOLQLITE_FXNS_SERVICE_HPP

#include <cstdint>
#include <string_view>
#include "sqlextpp/functions.hpp"

namespace smolqlite::fxns {

struct Service {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {};

  constexpr static auto kName = "smolqlite_service";

  void operator()(std::uint16_t timeoutMs) const;
};

}  // namespace smolqlite::fxns

#endif  // SMOLQLITE_FXNS_SERVICE_HPP
