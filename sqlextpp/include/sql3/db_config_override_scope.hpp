#ifndef SQLEXTPP_SQL3_DB_CONFIG_OVERRIDE_SCOPE_HPP
#define SQLEXTPP_SQL3_DB_CONFIG_OVERRIDE_SCOPE_HPP

#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

template <typename T>
class DbConfigOverrideScope {
 public:
  [[nodiscard]] DbConfigOverrideScope(Sqlite3 db, DbConfigKey<T> key, T value)
      : db_(db), key_(key), previous_(db.DbConfig(key)) {
    db_.SetDbConfig(key_, value);
  }

  DbConfigOverrideScope(const DbConfigOverrideScope&) = delete;
  DbConfigOverrideScope(DbConfigOverrideScope&&) = delete;
  auto operator=(const DbConfigOverrideScope&)
      -> DbConfigOverrideScope& = delete;
  auto operator=(DbConfigOverrideScope&&) -> DbConfigOverrideScope& = delete;

  ~DbConfigOverrideScope() {
    static_cast<void>(db_.TrySetDbConfig(key_, previous_));
  }

 private:
  Sqlite3 db_;
  DbConfigKey<T> key_;
  T previous_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_DB_CONFIG_OVERRIDE_SCOPE_HPP
