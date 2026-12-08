#include "sqlextpp/sql3/identifier.hpp"

#include <string>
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

}  // namespace sqlextpp
