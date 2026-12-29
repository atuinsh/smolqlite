#ifndef SMOLQLITE_TABLES_LOOSE_HPP
#define SMOLQLITE_TABLES_LOOSE_HPP

#include <string>

#include "config.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {
struct Identifier;
}  // namespace sqlextpp

namespace smolqlite::tables {

/// The groups whose rows a pass left inline because a chunk would not shrink
/// them. Triggers on the merged table forget a group once its rows change.
class Loose {
 public:
  Loose(sqlextpp::Sqlite3 db, ConfigId configId);

  [[nodiscard]] auto Name() const -> std::string;

  /// Whether triggers on `table` keep the groups up to date. They go away with
  /// a dropped table, and the groups stay behind.
  [[nodiscard]] auto Tracks(const sqlextpp::Identifier& table) const -> bool;

  void Create() const;

  void Clear() const;

 private:
  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_LOOSE_HPP
