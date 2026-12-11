#ifndef SMOLQLITE_FXNS_PRIV_READ_HPP
#define SMOLQLITE_FXNS_PRIV_READ_HPP

#include <cstdint>
#include <optional>

#include "sqlextpp/functions.hpp"

namespace smolqlite::fxns::priv {

struct Read {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = true,
      .Innocuous = true,
  };

  constexpr static auto kName = "_smolqlite_read";

  auto operator()(sqlextpp::Context& ctx, std::int64_t configId,
                  std::optional<sqlextpp::AnyValue> inlineColumn,
                  std::optional<sqlextpp::AnyValue> group,
                  std::optional<sqlextpp::AnyValue> ord) const
      -> std::optional<sqlextpp::AnyValue>;
};

}  // namespace smolqlite::fxns::priv

#endif  // SMOLQLITE_FXNS_PRIV_READ_HPP
