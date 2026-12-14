#include <catch2/catch_amalgamated.hpp>

#include <chrono>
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
