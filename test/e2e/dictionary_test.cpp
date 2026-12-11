#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string_view>

#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 64UZ * 1024,
    .Level = 3,
};

constexpr int kRowsPerSession = 40;
constexpr int kTrainingSessions = 200;
constexpr int kLaterSession = 1000;

constexpr std::string_view kInsertSessionsSql = R"(
WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i + 1 < {2} * {3})
INSERT INTO plain (grp, ord, body)
SELECT {0} + i / {3}, i % {3},
       printf('%s: tool call %d of session %d returned %s',
              {1}, i % {3}, {0} + i / {3}, hex(randomblob(256)))
  FROM n;
INSERT INTO merged (grp, ord, body_inline)
SELECT grp, ord, body FROM plain WHERE grp >= {0})";

constexpr std::string_view kPreamble =
    "'You are a coding agent. You can read files, run commands and edit "
    "code in the repository. Explain what you change and why, keep the diff "
    "small, and run the tests before you finish. ' || "
    "'The repository uses buck2, clang-format and clang-tidy.'";

void InsertSessions(const smolqlite::sqlutils::Db& db, int firstSession,
                    int sessions) {
  db.Exec(std::format(kInsertSessionsSql, firstSession, kPreamble, sessions,
                      kRowsPerSession)
              .c_str());
}

[[nodiscard]] auto PackedRows(const smolqlite::sqlutils::Db& db)
    -> std::int64_t {
  return db.Int("SELECT count(*) FROM merged WHERE body_inline IS x''");
}

}  // namespace

TEST_CASE("packing trains a dictionary that later chunks need to be read") {
  const smolqlite::sqlutils::Db writer{"file:/dictionary_test?vfs=memdb"};
  writer.CreateTable("plain");
  writer.CreateTable("merged");
  writer.Merge("merged", {kPackAll});

  InsertSessions(writer, 0, kTrainingSessions);
  writer.Service();
  REQUIRE(writer.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);
  REQUIRE(PackedRows(writer) == kTrainingSessions * kRowsPerSession);

  InsertSessions(writer, kLaterSession, 1);
  writer.Service();
  REQUIRE(PackedRows(writer) == (kTrainingSessions + 1) * kRowsPerSession);
  CHECK(writer.Int("SELECT count(*) FROM _smolqlite_1_dictionaries") == 1);

  {
    const smolqlite::sqlutils::Db reader{"file:/dictionary_test?vfs=memdb"};
    CHECK(reader.Mismatches("plain", "merged") == std::nullopt);
  }

  const smolqlite::sqlutils::Db reader{"file:/dictionary_test?vfs=memdb"};
  reader.Exec("DELETE FROM _smolqlite_1_dictionaries");
  CHECK(reader.Eval("(SELECT body FROM merged WHERE grp = 0 AND ord = 1)") ==
        reader.Eval("(SELECT body FROM plain WHERE grp = 0 AND ord = 1)"));
  CHECK_THROWS_WITH(reader.Eval(std::format(
                        "(SELECT body FROM merged WHERE grp = {} AND ord = 1)",
                        kLaterSession)),
                    Catch::Matchers::ContainsSubstring("dictionary"));
}

TEST_CASE("smolqlite_service packs a column merged before dictionaries") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("plain");
  db.CreateTable("merged");
  db.Merge("merged", {kPackAll});
  db.Exec("DROP TABLE _smolqlite_1_dictionaries");

  InsertSessions(db, 0, 1);
  db.Service();

  CHECK(PackedRows(db) == kRowsPerSession);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}
