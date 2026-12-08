#ifndef SQLEXTPP_SQL3_TRANSACTION_HPP
#define SQLEXTPP_SQL3_TRANSACTION_HPP

#include <string>
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

struct Transaction {
  [[nodiscard]] explicit Transaction(Sqlite3 db);

  Transaction(const Transaction&) = delete;
  Transaction(Transaction&&) = delete;
  auto operator=(const Transaction&) -> Transaction& = delete;
  auto operator=(Transaction&&) -> Transaction& = delete;

  ~Transaction();

  void Commit() &&;

 private:
  struct Sql {
    std::string Begin;
    std::string Commit;
    std::string Rollback;

    [[nodiscard]] static auto For(Sqlite3 db) -> Sql;
  };

  Sqlite3 db_;
  Sql sql_;
  bool committed_ = false;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_TRANSACTION_HPP
