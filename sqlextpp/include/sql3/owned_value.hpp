#ifndef SQLEXTPP_SQL3_OWNED_VALUE_HPP
#define SQLEXTPP_SQL3_OWNED_VALUE_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "sqlextpp/sql3/any_value.hpp"

namespace sqlextpp {

struct OwnedValue
    : std::variant<std::int64_t, double, std::string, std::vector<std::byte>> {
  [[nodiscard]] explicit OwnedValue(const AnyValue& value);

  [[nodiscard]] auto View() const -> AnyValue;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_OWNED_VALUE_HPP
