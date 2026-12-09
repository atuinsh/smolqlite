#ifndef SMOLQLITE_FXNS_PRIV_READ_HPP
#define SMOLQLITE_FXNS_PRIV_READ_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "sqlextpp/functions.hpp"

namespace smolqlite::fxns::priv {

struct Read {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = true,
      .Innocuous = true,
  };

  constexpr static auto kName = "_smolqlite_read";

  using Result =
      std::variant<sqlextpp::AnyValue, std::string, std::vector<std::byte>>;

  auto operator()(sqlextpp::Context& ctx, std::int64_t configId,
                  std::optional<sqlextpp::AnyValue> inlineColumn,
                  sqlextpp::AnyValue group, std::int64_t ord) const
      -> std::optional<Result>;
};

}  // namespace smolqlite::fxns::priv

#endif  // SMOLQLITE_FXNS_PRIV_READ_HPP
