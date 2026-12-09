#ifndef SQLEXTPP_SQL3_STORAGE_CLASS_HPP
#define SQLEXTPP_SQL3_STORAGE_CLASS_HPP

#include <sqlite3ext.h>

#include <cstdint>

namespace sqlextpp {

enum class StorageClass : std::uint8_t {
  kInteger = SQLITE_INTEGER,
  kReal = SQLITE_FLOAT,
  kText = SQLITE_TEXT,
  kBlob = SQLITE_BLOB,
  kNull = SQLITE_NULL,
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_STORAGE_CLASS_HPP
