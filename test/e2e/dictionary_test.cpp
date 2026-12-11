#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::Tier kFresh{std::chrono::milliseconds{0}, 8192, 1};
constexpr smolqlite::Tier kCold{std::chrono::days{1}, 64UZ * 1024, 9};

constexpr int kTrainingGroups = 100;

constexpr std::string_view kDictionaryCount =
    "SELECT count(*) FROM sqlite_schema WHERE name = "
    "'_smolqlite_1_dictionaries'";

void InsertGroups(const smolqlite::sqlutils::Db& db, int first, int count) {
  db.Exec(std::format(R"(
    WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i + 1 < {1} * 8)
    INSERT INTO plain (grp, ord, body)
    SELECT {0} + i / 8, i % 8,
           printf('tool call %d of session %d returned %s', i % 8, {0} + i / 8, hex(randomblob(2048)))
      FROM n;
    INSERT INTO merged (grp, ord, body_inline)
    SELECT grp, ord, body FROM plain WHERE grp >= {0})",
                      first, count)
              .c_str());
}

void Promote(const smolqlite::sqlutils::Db& db) {
  db.Exec(R"(
    UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - 86400000;
    UPDATE _smolqlite_1_chunks SET idle_since_ms = idle_since_ms - 86400000)");
  db.Service();
}

void CreateTables(const smolqlite::sqlutils::Db& db) {
  db.CreateTable("plain");
  db.CreateTable("merged");
  db.Merge("merged", {kFresh, kCold});
}

}  // namespace

TEST_CASE("promotion reads mixed frames and reuses the column dictionary") {
  const smolqlite::sqlutils::Db writer{"file:/dictionary_test?vfs=memdb"};
  CreateTables(writer);

  InsertGroups(writer, 0, kTrainingGroups);
  writer.Service();

  REQUIRE(writer.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);
  const auto dictionary_id =
      writer.Int("SELECT id FROM _smolqlite_1_dictionaries");

  const smolqlite::sqlutils::Db reader{"file:/dictionary_test?vfs=memdb"};
  CHECK(reader.Mismatches("plain", "merged") == std::nullopt);

  InsertGroups(writer, kTrainingGroups, 1);
  writer.Service();
  CHECK(reader.Mismatches("plain", "merged") == std::nullopt);

  Promote(writer);
  CHECK(writer.Int("SELECT count(*) FROM _smolqlite_1_chunks WHERE tier = 1") ==
        kTrainingGroups + 1);
  CHECK(writer.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);
  CHECK(writer.Int("SELECT id FROM _smolqlite_1_dictionaries") ==
        dictionary_id);
  CHECK(reader.Mismatches("plain", "merged") == std::nullopt);

  writer.Exec("DELETE FROM _smolqlite_1_dictionaries");
  CHECK_THROWS_WITH(
      reader.Eval("(SELECT body FROM merged WHERE grp = 0 AND ord = 1)"),
      Catch::Matchers::ContainsSubstring("dictionary"));
}

TEST_CASE("dictionary failures leave ordinary frames readable") {
  const smolqlite::sqlutils::Db db;
  CreateTables(db);

  InsertGroups(db, 0, kTrainingGroups);
  db.Service();
  REQUIRE(db.Mismatches("plain", "merged") == std::nullopt);

  SECTION("a missing table") {
    db.Exec("DROP TABLE _smolqlite_1_dictionaries");
  }

  SECTION("a mismatched dictionary id") {
    db.Exec("UPDATE _smolqlite_1_dictionaries SET id = id + 1");
  }

  SECTION("a dictionary row without data") {
    db.Exec(R"(
      ALTER TABLE _smolqlite_1_dictionaries RENAME TO damaged;
      CREATE TABLE _smolqlite_1_dictionaries AS SELECT id, NULL AS data FROM damaged)");
  }

  SECTION("a malformed dictionary") {
    db.Exec("UPDATE _smolqlite_1_dictionaries SET data = x'00'");
  }

  CHECK(db.Eval("(SELECT body FROM merged WHERE grp = 0 AND ord = 1)") ==
        db.Eval("(SELECT body FROM plain WHERE grp = 0 AND ord = 1)"));
  CHECK_THROWS_WITH(
      db.Eval("(SELECT body FROM merged WHERE grp = 99 AND ord = 1)"),
      Catch::Matchers::ContainsSubstring("dictionary"));

  CHECK_THROWS_WITH(Promote(db),
                    Catch::Matchers::ContainsSubstring("dictionary"));
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_chunks WHERE tier = 1") == 0);
}

TEST_CASE("rewriting a small column does not count the same bytes twice") {
  const smolqlite::sqlutils::Db db;
  CreateTables(db);

  constexpr int kSmallGroups = 40;
  InsertGroups(db, 0, kSmallGroups);
  db.Service();
  REQUIRE(db.Int("SELECT sum(length(data)) FROM _smolqlite_1_chunks") >
          512 * 1024);
  CHECK(db.Int(kDictionaryCount) == 0);

  Promote(db);
  CHECK(db.Int(kDictionaryCount) == 0);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);

  InsertGroups(db, kSmallGroups, kSmallGroups);
  db.Service();
  CHECK(db.Int(kDictionaryCount) == 1);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("flushing midway through a source counts only surviving bytes") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("plain");
  db.CreateTable("merged");

  constexpr smolqlite::Tier kWarm{std::chrono::milliseconds{0}, 512UZ * 1024,
                                  1};
  constexpr smolqlite::Tier kCool{std::chrono::days{1}, 640UZ * 1024, 3};
  db.Merge("merged", {kWarm, kCool});

  // The 920 KiB group packs as 300 | 300 + 160 | 160 and promotes to
  // 300 + 300 | 160 + 160. The first flush splits the middle source.
  db.Exec(R"(
    INSERT INTO plain VALUES
        (1, 1, CAST(randomblob(292 * 1024) || zeroblob(8192) AS BLOB)),
        (1, 2, CAST(randomblob(292 * 1024) || zeroblob(8192) AS BLOB)),
        (1, 3, CAST(randomblob(152 * 1024) || zeroblob(8192) AS BLOB)),
        (1, 4, CAST(randomblob(152 * 1024) || zeroblob(8192) AS BLOB));
    INSERT INTO merged (grp, ord, body_inline) SELECT * FROM plain)");
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 3);
  REQUIRE(db.Int(kDictionaryCount) == 0);

  Promote(db);
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_chunks WHERE tier = 1") == 2);
  CHECK(db.Int(kDictionaryCount) == 0);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("a single large chunk supplies multiple training samples") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("plain");
  db.CreateTable("merged");
  db.Merge("merged", {kFresh});

  db.Exec(R"(
    INSERT INTO plain VALUES
        (0, 0, CAST(randomblob(5 * 1024 * 1024) || zeroblob(8192) AS BLOB));
    INSERT INTO merged (grp, ord, body_inline) SELECT * FROM plain)");
  db.Service();
  REQUIRE(db.Int(kDictionaryCount) == 1);

  InsertGroups(db, 1, 1);
  db.Service();
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("training and the frames that depend on it roll back together") {
  const smolqlite::sqlutils::Db db;
  CreateTables(db);
  InsertGroups(db, 0, kTrainingGroups);

  db.Exec("SAVEPOINT before_training");
  db.Service();
  REQUIRE(db.Int(kDictionaryCount) == 1);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);

  db.Exec("ROLLBACK TO before_training");
  CHECK(db.Int(kDictionaryCount) == 0);
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 0);

  db.Exec("RELEASE before_training");
  db.Service();
  CHECK(db.Int(kDictionaryCount) == 1);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("the dictionary goes away with the last chunk") {
  const smolqlite::sqlutils::Db db;
  CreateTables(db);
  InsertGroups(db, 0, kTrainingGroups);
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);
  const auto first = db.Int("SELECT id FROM _smolqlite_1_dictionaries");

  db.Exec("DELETE FROM plain WHERE grp > 0; DELETE FROM merged WHERE grp > 0");
  db.Service();
  CHECK(db.Int("SELECT id FROM _smolqlite_1_dictionaries") == first);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);

  db.Exec("DELETE FROM plain; DELETE FROM merged");
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 0);
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 0);

  InsertGroups(db, 0, kTrainingGroups);
  db.Service();
  CHECK(db.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);
  CHECK(db.Int("SELECT id FROM _smolqlite_1_dictionaries") != first);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("rolling back a replaced dictionary keeps the old frames readable") {
  const smolqlite::sqlutils::Db db;
  CreateTables(db);
  InsertGroups(db, 0, kTrainingGroups);
  db.Service();
  const auto first = db.Int("SELECT id FROM _smolqlite_1_dictionaries");

  db.Exec("BEGIN; SAVEPOINT before_replacing");
  db.Exec("DELETE FROM plain; DELETE FROM merged");
  InsertGroups(db, 0, kTrainingGroups);
  db.Service();
  REQUIRE(db.Int("SELECT id FROM _smolqlite_1_dictionaries") != first);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);

  db.Exec("ROLLBACK TO before_replacing");
  REQUIRE(db.Int("SELECT id FROM _smolqlite_1_dictionaries") == first);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}
