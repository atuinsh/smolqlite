#ifndef SQLITE_MERGE_FXNS_PRIV_READ_HPP
#define SQLITE_MERGE_FXNS_PRIV_READ_HPP

#include <cstdint>
#include <optional>
#include <string_view>
#include "sqlextpp/functions.hpp"

namespace sqlmerg::fxns::priv {

struct Read {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {};

  constexpr static auto kName = "_merge_read";

  auto operator()(sqlextpp::Context& ctx, std::int64_t rowId,
                  std::optional<std::string_view> inlineColumn,
                  sqlextpp::AnyValue group, sqlextpp::AnyValue ord) const
      -> std::optional<std::string_view>;
};

}  // namespace sqlmerg::fxns::priv

#endif  // SQLITE_MERGE_FXNS_PRIV_READ_HPP
