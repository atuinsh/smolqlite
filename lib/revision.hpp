#ifndef SMOLQLITE_REVISION_HPP
#define SMOLQLITE_REVISION_HPP

#include <cstdint>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite {

struct Revision {
  std::int64_t Changes;
  unsigned int DataVersion;

  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db) -> Revision {
    return {.Changes = db.TotalChanges(), .DataVersion = db.DataVersion()};
  }

  [[nodiscard]] auto operator==(const Revision& other) const -> bool = default;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_REVISION_HPP
