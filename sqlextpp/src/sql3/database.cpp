#include "sqlextpp/sql3/database.hpp"

#include <sqlite3ext.h>

#include <string_view>

namespace sqlextpp {

auto Databases::Iterator::operator*() const noexcept -> std::string_view {
  return sqlite3_db_name(db_, index_);
}

auto Databases::Iterator::operator==(std::default_sentinel_t /*end*/
) const noexcept -> bool {
  return sqlite3_db_name(db_, index_) == nullptr;
}

}  // namespace sqlextpp
