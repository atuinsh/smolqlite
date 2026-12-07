#ifndef SMOLQLITE_FXNS_VERSION_HPP
#define SMOLQLITE_FXNS_VERSION_HPP

#include <string_view>
#include "sqlextpp/functions.hpp"

namespace smolqlite::fxns {

struct Version {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = true,
      .Innocuous = true,
  };

  constexpr static auto kName = "smolqlite_version";

  auto operator()() const noexcept -> std::string_view;
};

}  // namespace smolqlite::fxns

#endif  // SMOLQLITE_FXNS_VERSION_HPP
