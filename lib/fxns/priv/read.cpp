#include "read.hpp"

#include <optional>

namespace smolqlite::fxns::priv {

auto Read::operator()(sqlextpp::Context& /*ctx*/, std::int64_t /*configId*/,
                      std::optional<sqlextpp::AnyValue> inlineColumn,
                      std::optional<sqlextpp::AnyValue> /*group*/,
                      std::optional<sqlextpp::AnyValue> /*ord*/) const
    -> std::optional<sqlextpp::AnyValue> {
  // If the inline value contains data, let's just return that.
  if (inlineColumn) {
    return inlineColumn;
  }

  // TODO(markovejnovic): implement
  return std::nullopt;
}

}  // namespace smolqlite::fxns::priv
