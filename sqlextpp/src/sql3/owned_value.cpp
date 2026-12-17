#include "sqlextpp/sql3/owned_value.hpp"

#include <concepts>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "sqlextpp/sql3/any_value.hpp"

namespace sqlextpp {

OwnedValue::OwnedValue(const AnyValue& value)
    : variant(std::visit(
          []<typename T>(const T& alternative) -> variant {
            if constexpr (std::same_as<T, std::string_view>) {
              return std::string{alternative};
            } else if constexpr (std::same_as<T, std::span<const std::byte>>) {
              return std::vector(alternative.begin(), alternative.end());
            } else {
              return alternative;
            }
          },
          value)) {}

auto OwnedValue::View() const -> AnyValue {
  return std::visit(
      [](const auto& alternative) -> AnyValue { return alternative; }, *this);
}

}  // namespace sqlextpp
