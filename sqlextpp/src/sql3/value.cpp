#include "sqlextpp/sql3/value.hpp"

#include <sqlite3ext.h>

#include <cstddef>

#include "sqlextpp/exception.hpp"

namespace sqlextpp {

void Value::Expect(int type) const {
  const int actual = sqlite3_value_type(inner_);
  if (actual != type) {
    throw exception::TypeMismatch{type, actual};
  }
}

auto Value::Bytes() const noexcept -> std::size_t {
  return static_cast<std::size_t>(sqlite3_value_bytes(inner_));
}

}  // namespace sqlextpp
