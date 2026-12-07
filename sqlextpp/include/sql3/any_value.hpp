#ifndef SQLEXTPP_SQL3_ANY_VALUE_HPP
#define SQLEXTPP_SQL3_ANY_VALUE_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

namespace sqlextpp {

struct AnyValue : std::variant<std::monostate, std::int64_t, double,
                               std::string_view, std::span<const std::byte>> {
  using variant::variant;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_ANY_VALUE_HPP
