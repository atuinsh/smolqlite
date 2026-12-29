#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

SQLITE_EXTENSION_INIT3

namespace {

constexpr smolqlite::Tier kPackAll{std::chrono::milliseconds{0}, 4096, 1};

constexpr std::string_view kNewerFormat =
    "_smolqlite_config id 1 has format 2, but this version of smolqlite only "
    "supports formats up to 1; upgrade smolqlite";

constexpr const char* kUpgradeSql =
    "UPDATE _smolqlite_config SET format = 2, "
    "options = json_set(options, '$.unknown', 1) WHERE id = 1";

void CreatePacked(const smolqlite::sqlutils::Db& db) {
  db.CreateTable("t");
  db.CreateTable("other");
  db.Merge("t", {kPackAll});
  db.Merge("other", {kPackAll});
  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) VALUES ('g', 1, "
      "printf('%.64c', 'p'));"
      "INSERT INTO other (grp, ord, body_inline) VALUES ('g', 1, "
      "printf('%.64c', 'p'))");
  db.Service();
  db.Exec("INSERT INTO t (grp, ord, body_inline) VALUES ('g', 2, 'inline')");
}

void OpenFixture(const smolqlite::sqlutils::Db& db, const char* variable) {
  const char* const path = std::getenv(variable);
  REQUIRE(path != nullptr);
  std::ifstream file{path, std::ios::binary};
  REQUIRE(file.is_open());
  const std::string bytes{std::istreambuf_iterator<char>{file}, {}};

  auto* const copy =
      static_cast<unsigned char*>(sqlite3_malloc64(bytes.size()));
  REQUIRE(copy != nullptr);
  std::ranges::copy(bytes, copy);
  const auto size = static_cast<sqlite3_int64>(bytes.size());
  REQUIRE(sqlite3_deserialize(db.Get(), "main", copy, size, size,
                              SQLITE_DESERIALIZE_FREEONCLOSE |
                                  SQLITE_DESERIALIZE_RESIZEABLE) == SQLITE_OK);
}

}  // namespace

TEST_CASE("a column with a newer format is neither read nor packed") {
  const smolqlite::sqlutils::Db db{"file:/format_test?vfs=memdb"};
  CreatePacked(db);
  const smolqlite::sqlutils::Db newer{"file:/format_test?vfs=memdb"};

  SECTION("when the connection has not read the column") {
    newer.Exec(kUpgradeSql);
  }

  SECTION("when the connection has cached the column") {
    REQUIRE(
        db.Eval("(SELECT body = printf('%.64c', 'p') FROM t WHERE ord = 1)") ==
        "1");
    newer.Exec(kUpgradeSql);
  }

  CHECK_THROWS_WITH(db.Eval("(SELECT body FROM t WHERE ord = 1)"),
                    std::string{kNewerFormat});
  CHECK_THROWS_WITH(db.Service(), std::string{kNewerFormat});
  CHECK(db.Eval("(SELECT body_inline FROM t WHERE ord = 2)") == "'inline'");
  CHECK(db.Eval("(SELECT body = printf('%.64c', 'p') FROM other)") == "1");
}

TEST_CASE("smolqlite_column refuses a database with a newer format") {
  const smolqlite::sqlutils::Db db;
  CreatePacked(db);
  db.CreateTable("added");
  db.Exec(kUpgradeSql);

  CHECK_THROWS_WITH(db.Merge("added", {kPackAll}), std::string{kNewerFormat});
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_config") == 2);
}

TEST_CASE("a database from 0.1.0 stays readable, writable and packable") {
  const smolqlite::sqlutils::Db db;
  OpenFixture(db, "SMOLQLITE_V0_1_0_DB");
  REQUIRE(db.Int("SELECT count(DISTINCT tier) FROM _smolqlite_1_chunks") == 2);
  REQUIRE(db.Int("SELECT count(DISTINCT tier) FROM _smolqlite_2_chunks") == 2);
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_dead") > 0);
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_2_dictionaries") == 1);
  const auto matches = [&db] -> bool {
    return db.Mismatches("plain", "small") == std::nullopt &&
           db.Mismatches("plain", "trained") == std::nullopt;
  };
  CHECK(matches());

  db.Exec(R"(
    INSERT INTO plain SELECT DISTINCT grp, 300, printf('%.64c', 'n') FROM plain;
    INSERT INTO small(grp, ord, body_inline) SELECT * FROM plain WHERE ord = 300;
    INSERT INTO trained(grp, ord, body_inline) SELECT * FROM plain WHERE ord = 300;
    UPDATE plain SET body = 'rewritten' WHERE ord = 103;
    UPDATE small SET body_inline = 'rewritten' WHERE ord = 103;
    UPDATE trained SET body_inline = 'rewritten' WHERE ord = 103;
    DELETE FROM plain WHERE ord = 104;
    DELETE FROM small WHERE ord = 104;
    DELETE FROM trained WHERE ord = 104)");
  CHECK(matches());

  db.Service();
  CHECK(matches());
  CHECK(db.Int("SELECT count(*) FROM small WHERE ord = 300 AND "
               "body_inline IS x''") == 4);
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_dead") == 0);
  CHECK(db.Eval("(SELECT integrity_check FROM pragma_integrity_check)") ==
        "'ok'");
}
