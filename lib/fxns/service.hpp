#ifndef SMOLQLITE_FXNS_SERVICE_HPP
#define SMOLQLITE_FXNS_SERVICE_HPP

#include <cstdint>

#include "sqlextpp/functions.hpp"

namespace sqlextpp {
struct Context;
}  // namespace sqlextpp

namespace smolqlite::fxns {

struct Service {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = false,
      .Innocuous = false,
      .DirectOnly = true,
  };

  constexpr static auto kName = "smolqlite_service";

  void operator()(sqlextpp::Context& ctx, std::uint16_t timeoutMs) const;
};

}  // namespace smolqlite::fxns

#endif  // SMOLQLITE_FXNS_SERVICE_HPP
