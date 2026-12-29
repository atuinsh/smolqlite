#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <string>
#include <string_view>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    std::chrono::milliseconds{0}, 4096, 1};

}  // namespace

TEST_CASE("smolqlite_service keeps rows loose that a chunk would not shrink") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('random', 1, randomblob(64)), "
      "('repeated', 1, zeroblob(64))");
  db.Merge("t", {kPackAll});

  db.Service();
  CHECK(db.Eval("(SELECT group_concat(grp) FROM t WHERE body_inline IS x'')") ==
        "'repeated'");
  CHECK(db.Eval("(SELECT group_concat(grp) FROM _smolqlite_1_chunks)") ==
        "'repeated'");
}

TEST_CASE(
    "smolqlite_service moves past rows it found a chunk would not shrink") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('a', 1, randomblob(4096)), "
      "('a', 2, zeroblob(4096)), ('b', 1, zeroblob(4096))");
  db.Merge("t", {kPackAll});

  for (int pass = 0; pass < 3; ++pass) {
    db.Exec("SELECT smolqlite_service(0)");
  }
  CHECK(db.Eval("(SELECT group_concat(grp || ord) FROM t "
                "WHERE body_inline IS NOT x'')") == "'a1'");
}

TEST_CASE("smolqlite_service packs loose rows again once their group changes") {
  const char* const change = GENERATE(
      "INSERT INTO t (grp, ord, body_inline) SELECT grp, 2, body_inline FROM t",
      "UPDATE t SET body_inline = zeroblob(64)",
      "INSERT OR REPLACE INTO t (rowid, grp, ord, body_inline) "
      "SELECT rowid, grp, ord, zeroblob(64) FROM t",
      "DELETE FROM t; "
      "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, zeroblob(64))");
  CAPTURE(change);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, randomblob(64))");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline IS NOT x'' FROM t)") == "1");

  db.Exec(change);
  db.Service();
  CHECK(db.Eval("(SELECT count(*) FROM t WHERE body_inline IS NOT x'')") ==
        "0");
}

TEST_CASE("smolqlite_service writes a chunk back after its rows change") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, randomblob(64)), "
      "('g', 2, zeroblob(512))");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 2);

  // The row that is left in the chunk doesn't shrink on its own.
  db.Exec("DELETE FROM t WHERE ord = 2");
  db.Service();
  CHECK(db.Int("SELECT octet_length(body) FROM t") == 64);
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 1);
}

TEST_CASE("loose rows are tried again once a dictionary is trained") {
  constexpr std::string_view kText =
      "The build finished, and every test in the suite passed on the first "
      "attempt.";
  // The loose row comes first, in a group of its own or in the group whose
  // later rows train the dictionary.
  const auto* const group = GENERATE("1 + i / 8", "0");
  CAPTURE(group);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(
      std::format("INSERT INTO t (grp, ord, body_inline) VALUES (0, -1, '{}')",
                  kText)
          .c_str());
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 0);

  db.Exec(std::format(R"(
    WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 1200)
    INSERT INTO t (grp, ord, body_inline)
    SELECT {}, i, '{}' || hex(randomblob(2048)) FROM n)",
                      group, kText)
              .c_str());
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);
  CHECK(db.Int("SELECT count(*) FROM t WHERE body_inline IS NOT x''") == 0);
}

TEST_CASE("a table created anew forgets the loose rows of the old one") {
  const smolqlite::sqlutils::Db db;
  const auto recreate = [&db](std::string_view rows) -> void {
    db.Exec(
        std::format("DROP TABLE t;"
                    "CREATE TABLE t (grp NOT NULL, ord INTEGER NOT NULL, "
                    "body_inline, body GENERATED ALWAYS AS (_smolqlite_read(1, "
                    "body_inline, grp, ord)) VIRTUAL, UNIQUE (grp, ord));"
                    "INSERT INTO t (grp, ord, body_inline) VALUES {}",
                    rows)
            .c_str());
  };
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  recreate("('g', 1, randomblob(64)), ('g', 2, randomblob(64))");
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_loose") == 1);

  SECTION("before any of its own rows are left loose") {
    recreate("('g', 1, zeroblob(64))");
  }
  SECTION("after some of its own rows are left loose") {
    recreate("('h', 1, randomblob(64))");
    db.Service();
    REQUIRE(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 0);
    db.Exec(
        "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, zeroblob(64))");
  }
  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM t WHERE grp = 'g')") == "X''");
}

TEST_CASE("a trigger lost next to loose rows comes back") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec("INSERT INTO t (grp, ord, body) VALUES ('g', 1, randomblob(64))");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_loose") == 1);

  db.Exec(
      "DROP TRIGGER _smolqlite_1_reuse_insert;"
      "INSERT INTO t (grp, ord, body_inline) VALUES ('h', 1, 'new')");
  db.Service();
  CHECK(db.Int("SELECT count(*) FROM sqlite_schema "
               "WHERE name = '_smolqlite_1_reuse_insert'") == 1);
}
