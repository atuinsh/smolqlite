#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <string>

#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

}  // namespace

// TODO(markovejnovic): the read path takes an inline x'' as the packed
// marker; reject or escape a user-written x'' and drop [!shouldfail].
TEST_CASE("a packed body a user overwrites with x'' reads back as x''",
          "[!shouldfail]") {
  const std::string write = GENERATE(
      "UPDATE t SET body_inline = x'' WHERE ord = 1",
      "DELETE FROM t WHERE ord = 1; INSERT INTO t (grp, ord, body_inline) "
      "VALUES ('g', 1, x'')",
      "INSERT OR REPLACE INTO t (grp, ord, body_inline) VALUES ('g', 1, x'')");
  CAPTURE(write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, 'packed')");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");

  db.Exec(write.c_str());
  CHECK(db.Eval("(SELECT body FROM t WHERE ord = 1)") == "X''");
}

// TODO(markovejnovic): packing reads text as UTF-8, which pairs an unpaired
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

// TODO(markovejnovic): `_smolqlite_read` rejects a NULL group or order before
// sqlite checks NOT NULL; return the inline value for a NULL key and drop
// [!shouldfail].
TEST_CASE("a NULL group fails NOT NULL when an index reads the merged body",
          "[!shouldfail]") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec("CREATE INDEX t_body ON t (body)");

  CHECK_THROWS_WITH(
      db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES (NULL, 1, 'x')"),
      "NOT NULL constraint failed: t.grp");
}

// TODO(markovejnovic): the BEFORE INSERT order trigger makes sqlite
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

// TODO(markovejnovic): smolqlite_column finds a constraint on the body by the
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
