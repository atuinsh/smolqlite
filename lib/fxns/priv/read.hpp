#ifndef SMOLQLITE_FXNS_PRIV_READ_HPP
#define SMOLQLITE_FXNS_PRIV_READ_HPP

#include <cstdint>
#include <optional>
#include <variant>

#include "smolqlite/chunk.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/string.hpp"
#include "sqlextpp/sql3/value.hpp"

namespace sqlextpp {
struct Context;
}  // namespace sqlextpp

namespace smolqlite::fxns::priv {

struct Read {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = true,
      .Innocuous = true,
  };

  constexpr static auto kName = "_smolqlite_read";

  struct Result : std::variant<sqlextpp::Value, sqlextpp::AnyValue,
                               sqlextpp::EncodedTextView> {
    using variant::variant;

    explicit Result(const Chunk::Row& row);
  };

  auto operator()(sqlextpp::Context& ctx, std::int64_t configId,
                  sqlextpp::Value inlineColumn,
                  std::optional<sqlextpp::AnyValue> group,
                  std::optional<sqlextpp::AnyValue> ord, std::int64_t uid) const
      -> Result;
};

struct LegacyRead {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags =
      Read::kFunctionFlags;

  constexpr static auto kName = Read::kName;

  auto operator()(sqlextpp::Context& ctx, std::int64_t configId,
                  sqlextpp::Value inlineColumn,
                  std::optional<sqlextpp::AnyValue> group,
                  std::optional<sqlextpp::AnyValue> ord) const -> Read::Result;
};

}  // namespace smolqlite::fxns::priv

#endif  // SMOLQLITE_FXNS_PRIV_READ_HPP
