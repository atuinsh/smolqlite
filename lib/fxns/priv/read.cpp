#include "read.hpp"
#include <stdexcept>

namespace smolqlite::fxns::priv {

auto Read::operator()(sqlextpp::Context& /*ctx*/, std::int64_t /*rowId*/,
                      std::optional<std::string_view> inlineColumn,
                      sqlextpp::AnyValue /*group*/,
                      sqlextpp::AnyValue /*ord*/) const
    -> std::optional<std::string_view> {
  // If the inline value contains data, let's just return that.
  if (inlineColumn.has_value()) {
    return inlineColumn;
  }

  // TODO(markovejnovic): implement
  throw std::runtime_error{"not implemented"};
}

}  // namespace smolqlite::fxns::priv
