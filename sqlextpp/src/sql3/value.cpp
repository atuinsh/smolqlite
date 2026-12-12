#include "sqlextpp/sql3/value.hpp"

#include <sqlite3ext.h>

#include <cstddef>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/sql3/string.hpp"

namespace sqlextpp {

auto Value::Class() const noexcept -> StorageClass {
  return static_cast<StorageClass>(sqlite3_value_type(inner_));
}

auto Value::Encoding() const noexcept -> TextEncoding {
  return static_cast<TextEncoding>(sqlite3_value_encoding(inner_));
}

void Value::Expect(StorageClass expected) const {
  if (const StorageClass actual = Class(); actual != expected) {
    throw exception::TypeMismatch{expected, actual};
  }
}

auto Value::Bytes() const noexcept -> std::size_t {
  return static_cast<std::size_t>(sqlite3_value_bytes(inner_));
}

}  // namespace sqlextpp
