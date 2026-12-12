#ifndef SMOLQLITE_SEEN_WRITES_HPP
#define SMOLQLITE_SEEN_WRITES_HPP

#include <cstdint>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite {

struct SeenWrites {
  std::int64_t Own;
  unsigned int Others;

  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db) -> SeenWrites {
    return {.Own = db.TotalChanges(), .Others = db.DataVersion()};
  }

  [[nodiscard]] auto operator==(const SeenWrites& other) const
      -> bool = default;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_SEEN_WRITES_HPP
