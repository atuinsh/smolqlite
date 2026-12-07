#include "sqlextpp/sql3/client_data.hpp"

#include <sqlite3ext.h>

namespace sqlextpp {

auto ClientData::Contains(const char* key) const noexcept -> bool {
  return sqlite3_get_clientdata(db_, key) != nullptr;
}

void ClientData::Erase(const char* key) noexcept {
  sqlite3_set_clientdata(db_, key, nullptr, nullptr);
}

}  // namespace sqlextpp
