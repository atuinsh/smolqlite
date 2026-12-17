#include "sqlextpp/sql3/identifier.hpp"

#include <string>
#include <utility>

#include "sqlextpp/exception.hpp"

namespace sqlextpp {

Identifier::Identifier(std::string name) : name_(std::move(name)) {
  if (name_.contains('\0')) {
    throw exception::InvalidIdentifier{"must not contain a NUL character"};
  }
}

auto Identifier::Quoted() const -> std::string {
  std::string quoted{'"'};
  for (const char character : name_) {
    quoted.append(character == '"' ? 2 : 1, character);
  }
  quoted.push_back('"');
  return quoted;
}

}  // namespace sqlextpp
