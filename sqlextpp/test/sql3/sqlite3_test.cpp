#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/db_config_override_scope.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/statement.hpp"
#include "sqlextpp/sql3/string.hpp"
#include "sqlextpp/testing/db.hpp"

SQLITE_EXTENSION_INIT3

namespace {

constexpr sqlextpp::DbConfigKey<bool> kUnknownOption{.Option = 99999};

template <sqlextpp::FunctionFlags Flags>
struct ReturnsOne {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags = Flags;

  auto operator()() const -> std::int64_t { return 1; }
};

struct Plain : ReturnsOne<sqlextpp::FunctionFlags{}> {
  static constexpr auto kName = "plain";
};

struct Deterministic
    : ReturnsOne<sqlextpp::FunctionFlags{.Deterministic = true}> {
  static constexpr auto kName = "deterministic";
};

struct Innocuous : ReturnsOne<sqlextpp::FunctionFlags{.Innocuous = true}> {
  static constexpr auto kName = "innocuous";
};

struct DirectOnly : ReturnsOne<sqlextpp::FunctionFlags{.DirectOnly = true}> {
  static constexpr auto kName = "direct_only";
};

struct ActiveWriterSql {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "active_writer_sql";

  auto operator()(sqlextpp::Context& ctx) const
      -> std::optional<std::string_view> {
    return ctx.Db().ActiveWriter().transform(&sqlextpp::Statement::Sql);
  }
};

void RegisterFlagged(const sqlextpp::testing::Db& db) {
  sqlextpp::Sqlite3 sqlite{db.Get()};
  sqlite.CreateFunction<Plain>();
  sqlite.CreateFunction<Deterministic>();
  sqlite.CreateFunction<Innocuous>();
  sqlite.CreateFunction<DirectOnly>();
}

}  // namespace

TEST_CASE("SQL calls a function where its flags allow it") {
  const auto* const sql = GENERATE(
      as<const char*>{},
      "CREATE TABLE t (x, y AS (deterministic())); INSERT INTO t (x) VALUES "
      "(1)",
      "PRAGMA trusted_schema = OFF; CREATE VIEW v AS SELECT innocuous();"
      "SELECT * FROM v",
      "CREATE VIEW v AS SELECT plain(); SELECT * FROM v");
  CAPTURE(sql);
  const sqlextpp::testing::Db db;
  RegisterFlagged(db);
  CHECK_NOTHROW(db.Exec(sql));
}

TEST_CASE("SQL refuses a call its function's flags forbid") {
  const auto [sql, message] = GENERATE(table<const char*, std::string_view>({
      {"CREATE TABLE t (x, y AS (plain())); INSERT INTO t (x) VALUES (1)",
       "non-deterministic functions prohibited in generated columns"},
      {"PRAGMA trusted_schema = OFF; CREATE VIEW v AS SELECT plain();"
       "SELECT * FROM v",
       "unsafe use of plain()"},
      {"CREATE VIEW v AS SELECT direct_only(); SELECT * FROM v",
       "unsafe use of direct_only()"},
  }));
  CAPTURE(sql);
  const sqlextpp::testing::Db db;
  RegisterFlagged(db);
  CHECK_THROWS_WITH(db.Exec(sql), std::string{message});
}

TEST_CASE("Sqlite3::CreateFunction throws when sqlite refuses to replace it") {
  const sqlextpp::testing::Db db;
  sqlextpp::Sqlite3 sqlite{db.Get()};
  sqlite.CreateFunction<Plain>();
  auto query = sqlite.Prepare("SELECT 1");
  auto rows = query.Open();
  REQUIRE(rows.Step());

  CHECK_THROWS_MATCHES(
      sqlite.CreateFunction<Plain>(), sqlextpp::exception::FunctionRegistration,
      Catch::Matchers::Message("failed to register plain: unable to "
                               "delete/modify user-function due to active "
                               "statements"));
}

TEST_CASE("Sqlite3 rejects a db_config option sqlite does not know") {
  const sqlextpp::testing::Db db;
  sqlextpp::Sqlite3 sqlite{db.Get()};
  CHECK_THROWS_AS(sqlite.DbConfig(kUnknownOption),
                  sqlextpp::exception::UnsupportedDbConfig);
  CHECK_FALSE(sqlite.TrySetDbConfig(kUnknownOption, true));
}

TEST_CASE("DbConfigOverrideScope restores the option's value on exit") {
  const bool previous = GENERATE(false, true);
  const sqlextpp::testing::Db db;
  sqlextpp::Sqlite3 sqlite{db.Get()};
  sqlite.SetDbConfig(sqlextpp::db_config::kEnableTrigger, previous);

  {
    const sqlextpp::DbConfigOverrideScope scope{
        sqlite, sqlextpp::db_config::kEnableTrigger, !previous};
    CHECK(sqlite.DbConfig(sqlextpp::db_config::kEnableTrigger) == !previous);
  }

  CHECK(sqlite.DbConfig(sqlextpp::db_config::kEnableTrigger) == previous);
}

TEST_CASE(
    "Sqlite3::ActiveWriter finds a running write, not a reading or idle "
    "statement") {
  const sqlextpp::testing::Db db;
  sqlextpp::Sqlite3 sqlite{db.Get()};
  sqlite.CreateFunction<ActiveWriterSql>();
  db.Exec("CREATE TABLE t (x); INSERT INTO t VALUES (NULL)");
  const auto idle = sqlite.Prepare("INSERT INTO t VALUES (1)");

  CHECK(db.Eval("active_writer_sql()") == "NULL");
  db.Exec("UPDATE t SET x = active_writer_sql()");
  CHECK(db.Eval("(SELECT x FROM t)") ==
        "'UPDATE t SET x = active_writer_sql()'");
}

TEST_CASE("Sqlite3::Encoding reads the database's text encoding") {
  const auto [name, encoding] =
      GENERATE(table<std::string_view, sqlextpp::TextEncoding>({
          {"UTF-8", sqlextpp::TextEncoding::kUtf8},
          {"UTF-16le", sqlextpp::TextEncoding::kUtf16le},
          {"UTF-16be", sqlextpp::TextEncoding::kUtf16be},
      }));
  CAPTURE(name);
  const sqlextpp::testing::Db db;
  db.Exec(std::format("PRAGMA encoding = '{}'", name).c_str());
  CHECK(sqlextpp::Sqlite3{db.Get()}.Encoding() == encoding);
}

TEST_CASE("Sqlite3::Encoding throws when an authorizer ignores the pragma") {
  const sqlextpp::testing::Db db;
  const auto ignore_pragmas =
      [](void* /*data*/, int action, const char* /*pragma*/,
         const char* /*argument*/, const char* /*database*/,
         const char* /*trigger*/) -> int {
    return action == SQLITE_PRAGMA ? SQLITE_IGNORE : SQLITE_OK;
  };
  REQUIRE(sqlite3_set_authorizer(db.Get(), ignore_pragmas, nullptr) ==
          SQLITE_OK);
  CHECK_THROWS_AS(sqlextpp::Sqlite3{db.Get()}.Encoding(),
                  sqlextpp::exception::UnknownPragmaValue);
}

TEST_CASE("Sqlite3::HasAttachedDbs reports databases besides main and temp") {
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  db.Exec("CREATE TEMP TABLE t (x)");
  CHECK_FALSE(sqlite.HasAttachedDbs());

  db.Exec("ATTACH ':memory:' AS b");
  CHECK(sqlite.HasAttachedDbs());

  db.Exec("DETACH b");
  CHECK_FALSE(sqlite.HasAttachedDbs());
}

TEST_CASE("Statements exposes a prepared query until it is finalized") {
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  const auto statements = sqlite.Statements();
  CHECK(statements.empty());
  {
    const auto query = sqlite.Prepare("SELECT 42");
    auto current = statements.begin();
    REQUIRE(current != statements.end());
    const auto previous = current++;
    CHECK(current == statements.end());
    CHECK((*previous).Sql() == "SELECT 42");
    CHECK((*previous).IsReadOnly());
    CHECK_FALSE((*previous).IsBusy());
  }
  CHECK(statements.empty());
}
