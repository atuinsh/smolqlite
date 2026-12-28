#include "sqlextpp/sql3/transaction.hpp"

#include <fmt/format.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

Transaction::Transaction(Sqlite3 db) : db_(db), sql_(Sql::For(db)) {
  db_.Exec(sql_.Begin.c_str());
}

Transaction::~Transaction() {
  if (committed_) {
    return;
  }

  static_cast<void>(db_.TryExec(sql_.Rollback.c_str()));
}

void Transaction::Commit() && {
  db_.Exec(sql_.Commit.c_str());
  committed_ = true;
}

auto Transaction::Sql::For(Sqlite3 db) -> Sql {
  if (db.IsAutocommit()) {
    return {
        .Begin = "BEGIN IMMEDIATE",
        .Commit = "COMMIT",
        .Rollback = "ROLLBACK",
    };
  }

  static constinit std::atomic<std::uint64_t> next_id = 0;
  const auto name = fmt::format(
      "sqlextpp_{}", next_id.fetch_add(1, std::memory_order_relaxed));
  return {
      .Begin = fmt::format("SAVEPOINT {}", name),
      .Commit = fmt::format("RELEASE {}", name),
      .Rollback = fmt::format("ROLLBACK TO {0}; RELEASE {0}", name),
  };
}

}  // namespace sqlextpp
