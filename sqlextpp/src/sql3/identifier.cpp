#include "sqlextpp/sql3/identifier.hpp"

#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "sqlextpp/exception.hpp"

namespace sqlextpp {

Identifier::Identifier(std::string name) : name_(std::move(name)) {
  if (name_.empty()) {
    throw exception::InvalidIdentifier{"must not be empty"};
  }

  if (name_.contains('\0')) {
    throw exception::InvalidIdentifier{"must not contain a NUL character"};
  }
}

auto Identifier::Quoted() const -> std::string {
  return std::format(R"("{}")",
                     name_ | std::views::split('"') |
                         std::views::join_with(std::string_view{R"("")"}) |
                         std::ranges::to<std::string>());
}

}  // namespace sqlextpp
