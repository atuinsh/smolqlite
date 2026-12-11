#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <string>
#include <string_view>

#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

}  // namespace

TEST_CASE(
    "smolqlite refuses an x'' write that would read back a packed value") {
  const auto [setup, write,
              body] = GENERATE(table<std::string, std::string, std::string>({
      {"", "UPDATE t SET body_inline = x'' WHERE ord = 1", "'packed'"},
      {"", "UPDATE t SET body_inline = body_inline", "'packed'"},
      {"",
       "INSERT OR REPLACE INTO t (grp, ord, body_inline) "
       "VALUES ('g', 1, x'')",
       "'packed'"},
      {"UPDATE t SET body_inline = 'new' WHERE ord = 1",
       "UPDATE t SET body_inline = x'' WHERE ord = 1", "'new'"},
      {"DELETE FROM t WHERE ord = 1",
       "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, x'')", "NULL"},
      {"DELETE FROM t WHERE ord = 1; INSERT INTO t (grp, ord, "
       "body_inline) VALUES ('g', 5, x'')",
       "UPDATE t SET ord = 1 WHERE ord = 5", "NULL"},
  }));
  CAPTURE(setup, write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, 'packed')");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");
  if (!setup.empty()) {
    db.Exec(setup.c_str());
  }

  CHECK_THROWS_WITH(db.Exec(write.c_str()),
                    "smolqlite: cannot write x'' over a packed value");
  CHECK(db.Eval("(SELECT body FROM t WHERE ord = 1)") == body);
}

TEST_CASE("smolqlite refuses moving x'' onto a packed rowid order") {
  const std::string write = GENERATE("UPDATE t SET ord = 1 WHERE ord = 5",
                                     "UPDATE t SET rowid = 1 WHERE ord = 5");
  CAPTURE(write);
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp TEXT NOT NULL, ord INTEGER PRIMARY KEY, body, "
      "UNIQUE (grp, ord))");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, 'packed')");
  db.Merge("t", {kPackAll});
  db.Service();
  db.Exec("DELETE FROM t WHERE ord = 1");
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 5, x'')");

  CHECK_THROWS_WITH(db.Exec(write.c_str()),
                    "smolqlite: cannot write x'' over a packed value");
  CHECK(db.Eval("(SELECT group_concat(ord) FROM t)") == "'5'");
}

TEST_CASE("x'' reads back as x'' at a key no chunk holds") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, 'a'), ('g', 2, NULL), "
      "('g', 3, 'c')");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT group_concat(first_ord || '-' || last_ord) FROM "
                  "_smolqlite_1_chunks)") == "'1-3'");

  db.Exec("UPDATE t SET body_inline = x'' WHERE ord = 2");
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 4, x'')");
  CHECK(db.Eval("(SELECT body FROM t WHERE ord = 2)") == "X''");
  CHECK(db.Eval("(SELECT body FROM t WHERE ord = 4)") == "X''");
}

TEST_CASE("a body that holds x'' before merging reads back as x''") {
  const std::string strict = GENERATE("", " STRICT");
  CAPTURE(strict);
  const smolqlite::sqlutils::Db db;
  db.Exec(std::format("CREATE TABLE t (grp TEXT NOT NULL, ord INTEGER NOT "
                      "NULL, body BLOB, UNIQUE (grp, ord)){}",
                      strict)
              .c_str());
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, x'')");
  db.Merge("t", {kPackAll});

  CHECK(db.Eval("(SELECT body FROM t)") == "X''");
}

TEST_CASE("a packed row keeps its value through an update that keeps its key") {
  const std::string write =
      GENERATE("UPDATE t SET ord = ord", "UPDATE t SET grp = grp",
               "UPDATE t SET grp = grp, ord = ord");
  CAPTURE(write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, 'packed')");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");

  db.Exec(write.c_str());
  CHECK(db.Eval("(SELECT body FROM t)") == "'packed'");
}

// TODO(#36): packing reads text as UTF-8, which pairs an unpaired
// surrogate with the unit after it; pack UTF-16 text in the database's own
// encoding and drop [!shouldfail].
TEST_CASE("packing keeps the bytes of ill-formed UTF-16 text",
          "[!shouldfail]") {
  const smolqlite::sqlutils::Db db;
  db.Exec("PRAGMA encoding = 'UTF-16le'");
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, CAST(x'00d84100' AS "
      "TEXT))");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");

  CHECK(db.Eval("(SELECT hex(CAST(body AS BLOB)) FROM t)") == "'00D84100'");
}

TEST_CASE("a NULL group fails NOT NULL, or is skipped by OR IGNORE") {
  const bool indexed = GENERATE(false, true);
  const std::string body = GENERATE("'x'", "x''");
  CAPTURE(indexed, body);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  if (indexed) {
    db.Exec("CREATE INDEX t_body ON t (body)");
  }

  const auto insert = [&body](std::string_view conflict) -> std::string {
    return std::format(
        "INSERT {}INTO t (grp, ord, body_inline) VALUES (NULL, 1, {})",
        conflict, body);
  };
  CHECK_THROWS_WITH(db.Exec(insert("").c_str()),
                    "NOT NULL constraint failed: t.grp");
  CHECK_NOTHROW(db.Exec(insert("OR IGNORE ").c_str()));
  CHECK(db.Int("SELECT count(*) FROM t") == 0);
}

TEST_CASE("an order that overflows to REAL is refused as a non-integer") {
  const std::string body = GENERATE("'x'", "x''");
  CAPTURE(body);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(std::format("INSERT INTO t (grp, ord, body_inline) "
                      "VALUES ('g', -9223372036854775808, {})",
                      body)
              .c_str());

  CHECK_THROWS_WITH(db.Exec("UPDATE t SET ord = ord - 2"),
                    "smolqlite: order values must be integers");
  CHECK(db.Eval("(SELECT ord FROM t)") == "-9223372036854775808");
}

// TODO(#39): the BEFORE INSERT order trigger makes sqlite
// type-check a STRICT row before it resolves a rowid conflict; enforce
// integer orders from an AFTER trigger and drop [!shouldfail].
TEST_CASE("INSERT OR IGNORE skips a mistyped row at a taken key",
          "[!shouldfail]") {
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp TEXT NOT NULL, ord INTEGER PRIMARY KEY, body BLOB, "
      "UNIQUE (grp, ord)) STRICT");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, x'01')");
  db.Merge("t", {kPackAll});

  CHECK_NOTHROW(db.Exec(
      "INSERT OR IGNORE INTO t (grp, ord, body_inline) VALUES ('g', 1, 'x')"));
  CHECK(db.Eval("(SELECT body FROM t)") == "X'01'");
}

// TODO(#40): smolqlite_column finds a constraint on the body by the
// mentions of it the rename adds, and a UNIQUE or REFERENCES column constraint
// adds none, so packing breaks the constraint and every smolqlite_service
// fails; refuse such a body and drop [!shouldfail].
TEST_CASE("smolqlite_column refuses a body under a column constraint",
          "[!shouldfail]") {
  const std::string constraint = GENERATE("UNIQUE", "REFERENCES parent (x)");
  CAPTURE(constraint);
  const smolqlite::sqlutils::Db db;
  db.Exec("PRAGMA foreign_keys = ON");
  db.Exec("CREATE TABLE parent (x PRIMARY KEY); INSERT INTO parent VALUES (1)");
  db.Exec(std::format("CREATE TABLE t (grp NOT NULL, ord INTEGER NOT NULL, "
                      "body {}, UNIQUE (grp, ord))",
                      constraint)
              .c_str());
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, 1), ('g', 2, NULL)");

  CHECK_THROWS_WITH(
      db.Merge("t", {kPackAll}),
      Catch::Matchers::ContainsSubstring("cannot merge a column of t: body"));
}
