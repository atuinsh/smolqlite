#include <catch2/catch_amalgamated.hpp>

#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/transaction.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("Transaction keeps its writes only when committed") {
  const auto [enclosed, commit, rows] =
      GENERATE(table<bool, bool, std::string_view>({
          {false, true, "1"},
          {false, false, "0"},
          {true, true, "2"},
          {true, false, "1"},
      }));
  CAPTURE(enclosed, commit);
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  db.Exec("CREATE TABLE t (x)");
  if (enclosed) {
    db.Exec("BEGIN; INSERT INTO t VALUES (0)");
  }

  {
    sqlextpp::Transaction transaction{sqlite};
    db.Exec("INSERT INTO t VALUES (1)");
    if (commit) {
      std::move(transaction).Commit();
    }
  }

  CHECK(db.Eval("(SELECT count(*) FROM t)") == rows);
  CHECK(sqlite.IsAutocommit() == !enclosed);
}

TEST_CASE("a Transaction nested in another rolls back only its own writes") {
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  db.Exec("CREATE TABLE t (x)");

  {
    sqlextpp::Transaction outer{sqlite};
    db.Exec("INSERT INTO t VALUES (1)");
    {
      const sqlextpp::Transaction inner{sqlite};
      db.Exec("INSERT INTO t VALUES (2)");
    }
    std::move(outer).Commit();
  }

  CHECK(db.Eval("(SELECT group_concat(x) FROM t)") == "'1'");
}
