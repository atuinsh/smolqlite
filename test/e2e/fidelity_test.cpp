#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    std::chrono::milliseconds{0}, 4096, 1};

constexpr int kRepeats = 64;
constexpr int kOverflowRepeats = 4096;
constexpr std::string_view kPacked = "printf('%.64c', 'p')";

}  // namespace

TEST_CASE(
    "smolqlite refuses an x'' write that would read back a packed value") {
  const auto [setup, write,
              body] = GENERATE(table<std::string, std::string, std::string>({
      {"", "UPDATE t SET body_inline = x'' WHERE ord = 1",
       std::string{kPacked}},
      {"", "UPDATE t SET body_inline = body_inline", std::string{kPacked}},
      {"",
       "INSERT OR REPLACE INTO t (grp, ord, body_inline) "
       "VALUES ('g', 1, x'')",
       std::string{kPacked}},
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
  db.Exec(
      std::format("INSERT INTO t (grp, ord, body) VALUES ('g', 1, {})", kPacked)
          .c_str());
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");
  if (!setup.empty()) {
    db.Exec(setup.c_str());
  }

  CHECK_THROWS_WITH(db.Exec(write.c_str()),
                    "smolqlite: cannot write x'' over a packed value");
  CHECK(db.Eval(std::format("(SELECT body FROM t WHERE ord = 1) IS {}",
                            body)) == "1");
}

TEST_CASE("smolqlite refuses moving x'' onto a packed rowid order") {
  const std::string write = GENERATE("UPDATE t SET ord = 1 WHERE ord = 5",
                                     "UPDATE t SET rowid = 1 WHERE ord = 5");
  CAPTURE(write);
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp TEXT NOT NULL, ord INTEGER PRIMARY KEY, body, "
      "UNIQUE (grp, ord))");
  db.Exec(
      std::format("INSERT INTO t (grp, ord, body) VALUES ('g', 1, {})", kPacked)
          .c_str());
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
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, printf('%.64c', 'a')), "
      "('g', 2, NULL), ('g', 3, printf('%.64c', 'c'))");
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

TEST_CASE("a row packed after it held x'' is not marked dead") {
  const bool merged_first = GENERATE(false, true);
  const std::string write =
      GENERATE("UPDATE t SET body_inline = printf('%.64c', 'x')",
               "DELETE FROM t; INSERT INTO t (grp, ord, body_inline) "
               "VALUES ('g', 1, printf('%.64c', 'x'))");
  CAPTURE(merged_first, write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  if (merged_first) {
    db.Merge("t", {kPackAll});
    db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, x'')");
  } else {
    db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, x'')");
    db.Merge("t", {kPackAll});
  }

  db.Exec(write.c_str());
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_dead") == 0);
}

TEST_CASE("a key is marked dead only if a chunk covers it") {
  const auto [ord, dead] = GENERATE(table<int, std::string>({
      {1, "'1'"},
      {4, "NULL"},
  }));
  const std::string write =
      GENERATE("DELETE FROM t", "UPDATE t SET body_inline = 'new'");
  CAPTURE(ord, write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, printf('%.64c', 'a')), "
      "('g', 3, printf('%.64c', 'c'))");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT group_concat(first_ord || '-' || last_ord) FROM "
                  "_smolqlite_1_chunks)") == "'1-3'");
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 4, x'')");

  db.Exec(std::format("{} WHERE ord = {}", write, ord).c_str());
  CHECK(db.Eval("(SELECT group_concat(ord) FROM _smolqlite_1_dead)") == dead);
}

TEST_CASE("a packed row keeps its value through an update that keeps its key") {
  const std::string write =
      GENERATE("UPDATE t SET ord = ord", "UPDATE t SET grp = grp",
               "UPDATE t SET grp = grp, ord = ord");
  CAPTURE(write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      std::format("INSERT INTO t (grp, ord, body) VALUES ('g', 1, {})", kPacked)
          .c_str());
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");

  db.Exec(write.c_str());
  CHECK(db.Eval(std::format("(SELECT body FROM t) IS {}", kPacked)) == "1");
}

TEST_CASE("a merged body reads ill-formed UTF-16 text as a plain column does") {
  const auto [encoding, unit] = GENERATE(table<std::string, std::string>({
      {"UTF-16le", "00D84100"},
      {"UTF-16be", "D8000041"},
      {"UTF-16le", "00DC"},
      {"UTF-16be", "DEE9"},
      {"UTF-16le", "FFFE4100"},
      {"UTF-16le", "FEFF4100"},
      {"UTF-16be", "FEFF0041"},
      {"UTF-16be", "FFFE0041"},
  }));
  const int repeats = GENERATE(kRepeats, kOverflowRepeats);
  CAPTURE(encoding, unit, repeats);
  const std::string hex = std::views::repeat(unit, repeats) | std::views::join |
                          std::ranges::to<std::string>();
  const smolqlite::sqlutils::Db db;
  db.Exec(std::format("PRAGMA encoding = '{}'", encoding).c_str());
  for (const std::string_view table : {"t", "plain"}) {
    db.CreateTable(table);
    db.Exec(std::format("INSERT INTO {} (grp, ord, body) VALUES ('g', 1, "
                        "CAST(x'{}' AS TEXT))",
                        table, hex)
                .c_str());
  }
  db.Merge("t", {kPackAll});
  const bool packed = GENERATE(false, true);
  CAPTURE(packed);
  if (packed) {
    db.Service();
    REQUIRE(db.Eval("(SELECT body_inline FROM t)") == "X''");
  }

  CHECK(db.Eval("(SELECT typeof(body) FROM t)") == "'text'");
  CHECK(db.Eval("(SELECT hex(CAST(body AS BLOB)) FROM t)") ==
        db.Eval("(SELECT hex(CAST(body AS BLOB)) FROM plain)"));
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

// A plain table skips these rows. Once a table has a generated column, sqlite
// type-checks a STRICT row before it looks for conflicts.
TEST_CASE("a mistyped write fails at a taken key instead of being skipped") {
  const std::string write = GENERATE(
      "INSERT OR IGNORE INTO t (grp, ord, body_inline) VALUES ('g', 1, 'x')",
      "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, 'x') "
      "ON CONFLICT DO NOTHING",
      "UPDATE OR IGNORE t SET ord = 1, body_inline = 'x' WHERE ord = 2",
      "INSERT OR IGNORE INTO t (grp, ord, body_inline) "
      "VALUES ('g', 3, x'03'), ('g', 1, 'x')");
  CAPTURE(write);
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp TEXT NOT NULL, ord INTEGER PRIMARY KEY, body BLOB, "
      "UNIQUE (grp, ord)) STRICT");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, x'01'), ('g', 2, x'02')");
  db.Merge("t", {kPackAll});

  CHECK_THROWS_WITH(db.Exec(write.c_str()),
                    "cannot store TEXT value in BLOB column t.body_inline");
  CHECK(db.Int("SELECT count(*) FROM t") == 2);
  CHECK(db.Eval("(SELECT body FROM t WHERE ord = 1)") == "X'01'");
  CHECK(db.Eval("(SELECT body FROM t WHERE ord = 2)") == "X'02'");
}
