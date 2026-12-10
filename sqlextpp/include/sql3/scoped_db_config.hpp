#ifndef SQLEXTPP_SQL3_SCOPED_DB_CONFIG_HPP
#define SQLEXTPP_SQL3_SCOPED_DB_CONFIG_HPP

#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

template <typename T>
class ScopedDbConfig {
 public:
  [[nodiscard]] ScopedDbConfig(Sqlite3 db, DbConfigKey<T> key, T value)
      : db_(db), key_(key), previous_(db.DbConfig(key)) {
    db_.SetDbConfig(key_, value);
  }

  ScopedDbConfig(const ScopedDbConfig&) = delete;
  ScopedDbConfig(ScopedDbConfig&&) = delete;
  auto operator=(const ScopedDbConfig&) -> ScopedDbConfig& = delete;
  auto operator=(ScopedDbConfig&&) -> ScopedDbConfig& = delete;

  ~ScopedDbConfig() { static_cast<void>(db_.TrySetDbConfig(key_, previous_)); }

 private:
  Sqlite3 db_;
  DbConfigKey<T> key_;
  T previous_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_SCOPED_DB_CONFIG_HPP
