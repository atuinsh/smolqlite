#include "sqlextpp/sql3/database.hpp"

#include <sqlite3ext.h>

#include <string_view>

namespace sqlextpp {

auto Databases::Iterator::operator*() const noexcept -> Database {
  const char* const name = sqlite3_db_name(db_, index_);
  const char* const file = sqlite3_db_filename(db_, name);
  unsigned int version = 0;
  static_cast<void>(
      sqlite3_file_control(db_, name, SQLITE_FCNTL_DATA_VERSION, &version));
  return {
      .Name = name,
      .File = file == nullptr ? std::string_view{} : std::string_view{file},
      .DataVersion = version,
  };
}

auto Databases::Iterator::operator==(std::default_sentinel_t /*end*/
) const noexcept -> bool {
  return sqlite3_db_name(db_, index_) == nullptr;
}

}  // namespace sqlextpp
