#include <sqlite3.h>
#include <sqlite3ext.h>

#include <catch2/catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "smolqlite/tier.hpp"
#include "sqlutils/db.hpp"

namespace {

using Tier = smolqlite::sqlutils::Db::Tier;

constexpr Tier kFresh{std::chrono::milliseconds{0}, 4096, 1};

constexpr Tier kWeek{std::chrono::days{7}, 64UZ * 1024, 9};

constexpr std::string_view kExtents = R"((
  SELECT group_concat(format('%s:%d:%d-%d', grp, tier, first_ord, last_ord),
                      ' ' ORDER BY grp, first_ord)
    FROM _smolqlite_1_chunks))";

constexpr std::string_view kDeadCount =
    "SELECT count(*) FROM _smolqlite_1_dead";

constexpr std::string_view kSweep =
    "(SELECT format('%d-%d', after_id, through_id) FROM _smolqlite_1_sweep)";

constexpr std::chrono::milliseconds kPassTimeout{500};

/// Uses up the time of a pass whenever the sweep starts to check a suspect.
class SlowSuspects final {
 public:
  explicit SlowSuspects(sqlite3* db) : db_(db) {
    sqlite3_trace_v2(db_, SQLITE_TRACE_STMT, &Delay, nullptr);
  }

  SlowSuspects(const SlowSuspects&) = delete;
  SlowSuspects(SlowSuspects&&) = delete;
  auto operator=(const SlowSuspects&) -> SlowSuspects& = delete;
  auto operator=(SlowSuspects&&) -> SlowSuspects& = delete;

  ~SlowSuspects() { sqlite3_trace_v2(db_, 0, nullptr, nullptr); }

 private:
  static auto Delay(unsigned /*event*/, void* /*context*/, void* /*statement*/,
                    void* sql) -> int {
    if (std::string_view{static_cast<const char*>(sql)}.contains(
            "idle_since_ms, length(data) FROM")) {
      std::this_thread::sleep_for(kPassTimeout);
    }
    return 0;
  }

  sqlite3* db_;
};

class Notes final {
 public:
  explicit Notes(std::vector<Tier> tiers) {
    db_.CreateTable("merged");
    db_.CreateTable("plain");
    db_.Merge("merged", std::move(tiers));
  }

  void Write(std::string_view sql) const {
    constexpr std::array kTables{
        std::pair{"merged", "body_inline"},
        std::pair{"plain", "body"},
    };
    std::ranges::for_each(kTables, [&](const auto& columns) -> void {
      const auto& [table, body] = columns;
      db_.Exec(std::vformat(sql, std::make_format_args(table, body)).c_str());
    });
  }

  void Fill(std::string_view text) const {
    Write(std::format(R"(
      WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 40)
      INSERT INTO {{0}} (grp, ord, {{1}})
      SELECT grp, i, format('{} %d of %s: %s', i, grp, hex(zeroblob(8)))
        FROM n, (SELECT 'a' AS grp UNION ALL SELECT 'b'))",
                      text));
  }

  void Promote() const {
    db_.Exec(std::format("UPDATE _smolqlite_1_checkpoints "
                         "SET time_ms = time_ms - {0};"
                         "UPDATE _smolqlite_1_chunks "
                         "SET idle_since_ms = idle_since_ms - {0}",
                         kWeek.IdleTime().count())
                 .c_str());
    db_.Service();
  }

  [[nodiscard]] auto Holding(std::string_view text) const -> std::int64_t {
    return db_.Int(
        std::format("SELECT count(*) FROM _smolqlite_1_chunks "
                    "WHERE instr(unzstd(substr(data, 2)), CAST('{}' AS BLOB))",
                    text));
  }

  [[nodiscard]] auto Mismatches() const -> std::optional<std::string> {
    return db_.Mismatches("plain", "merged");
  }

  [[nodiscard]] auto operator->() const -> const smolqlite::sqlutils::Db* {
    return &db_;
  }

 private:
  smolqlite::sqlutils::Db db_;
};

}  // namespace

TEST_CASE("a chunk goes away once all of its rows are deleted") {
  const bool promoted = GENERATE(false, true);
  CAPTURE(promoted);
  const Notes notes{{kFresh, kWeek}};
  notes.Fill("note");
  notes->Service();
  if (promoted) {
    notes.Promote();
  }
  const int tier = promoted ? 1 : 0;
  REQUIRE(notes->Eval(kExtents) ==
          std::format("'a:{0}:1-40 b:{0}:1-40'", tier));

  notes.Write("DELETE FROM {0} WHERE grp = 'b'");
  notes->Service();
  CHECK(notes->Eval(kExtents) == std::format("'a:{}:1-40'", tier));
  CHECK(notes->Int(kDeadCount) == 0);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("a chunk loses the bytes of its deleted and overwritten rows") {
  const std::string write =
      GENERATE("DELETE FROM {0} WHERE grp = 'a' AND ord = 40",
               "UPDATE {0} SET {1} = 'replaced' WHERE grp = 'a' AND ord = 40",
               "INSERT OR REPLACE INTO {0} (grp, ord, {1}) "
               "VALUES ('a', 40, 'replaced')",
               "INSERT INTO {0} (grp, ord, {1}) VALUES ('c', 1, 'moved');"
               "UPDATE OR REPLACE {0} SET grp = 'a', ord = 40 WHERE grp = 'c'");
  const bool promoted = GENERATE(false, true);
  CAPTURE(write, promoted);
  const Notes notes{{kFresh, kWeek}};
  notes.Fill("note");
  notes->Service();
  if (promoted) {
    notes.Promote();
  }
  REQUIRE(notes.Holding("note 40 of a") == 1);
  const auto idle_since = notes->Int(
      "SELECT idle_since_ms FROM _smolqlite_1_chunks "
      "WHERE grp = 'a'");

  notes.Write(write);
  notes->Exec("SELECT smolqlite_service(0)");
  CHECK(notes.Holding("note 40 of a") == 0);
  CHECK(notes->Int(std::format("SELECT count(*) FROM _smolqlite_1_chunks "
                               "WHERE grp = 'a' AND first_ord = 1 "
                               "AND last_ord = 39 AND tier = {} "
                               "AND idle_since_ms = {}",
                               promoted ? 1 : 0, idle_since)) == 1);
  CHECK(notes->Int(kDeadCount) == 0);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("rows written again at deleted keys are packed") {
  const bool promoted = GENERATE(false, true);
  CAPTURE(promoted);
  const Notes notes{{kFresh, kWeek}};
  notes.Fill("first");
  notes->Service();
  if (promoted) {
    notes.Promote();
  }

  notes.Write("DELETE FROM {0}");
  notes.Fill("second");
  notes->Service();
  CHECK(notes->Int("SELECT count(*) FROM merged "
                   "WHERE body_inline IS NOT x''") == 0);
  CHECK(notes.Holding("first") == 0);
  CHECK(notes->Eval(kExtents) == "'a:0:1-40 b:0:1-40'");
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("a chunk goes away once REPLACE overwrites all of its rows") {
  const Notes notes{{kFresh, kWeek}};
  notes.Fill("first");
  notes->Service();

  notes.Write(
      "INSERT OR REPLACE INTO {0} (grp, ord, {1}) "
      "SELECT grp, ord, 'second' FROM {0}");
  notes.Write("DELETE FROM {0}");
  notes->Service();
  CHECK(notes->Int("SELECT count(*) FROM _smolqlite_1_chunks") == 0);
  CHECK(notes->Int(kDeadCount) == 0);
}

TEST_CASE("a chunk loses the row that REPLACE moves to another key") {
  const Notes notes{{kFresh, kWeek}};
  notes.Fill("note");
  notes->Service();
  REQUIRE(notes.Holding("note 40 of a") == 1);

  notes.Write(
      "INSERT OR REPLACE INTO {0} (rowid, grp, ord, {1}) "
      "SELECT rowid, 'c', 1, 'moved' FROM {0} WHERE grp = 'a' AND ord = 40");
  REQUIRE(notes->Int(kDeadCount) == 0);
  notes->Service();
  CHECK(notes.Holding("note 40 of a") == 0);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("a chunk with a corrupt range or data is not taken for a lost one") {
  const std::string_view corrupt = GENERATE(
      "UPDATE _smolqlite_1_chunks SET first_ord = 1000, last_ord = 1001",
      "UPDATE _smolqlite_1_chunks SET first_ord = 50",
      "UPDATE _smolqlite_1_chunks SET row_count = 41, data = x'00'",
      "UPDATE _smolqlite_1_chunks SET row_count = 41, "
      "data = x'0128b52ffda001000004'");
  CAPTURE(corrupt);
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes->Service();
  notes->Exec(std::string{corrupt}.c_str());

  notes->Exec(
      "INSERT INTO merged (grp, ord, body_inline) VALUES ('c', 1, 'c')");
  notes->Service();
  CHECK(notes->Int("SELECT count(*) FROM _smolqlite_1_chunks "
                   "WHERE grp IN ('a', 'b')") == 2);
}

TEST_CASE("a chunk with x'' values in its range does not stop packing") {
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes.Write("UPDATE {0} SET {1} = x'' WHERE ord = 20");
  notes->Service();
  REQUIRE(notes->Eval(kExtents) == "'a:0:1-40 b:0:1-40'");

  notes.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('c', 1, hex(zeroblob(500)))");
  constexpr int kPasses = 3;
  for (int pass = 0; pass < kPasses; ++pass) {
    notes->Exec("SELECT smolqlite_service(0)");
  }
  CHECK(notes->Int("SELECT count(*) FROM merged "
                   "WHERE grp = 'c' AND body_inline IS x''") == 1);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("an interrupted sweep continues after the last chunk it checked") {
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes.Write("UPDATE {0} SET {1} = x'' WHERE grp = 'a' AND ord = 20");
  notes->Service();
  REQUIRE(notes->Eval(kExtents) == "'a:0:1-40 b:0:1-40'");
  notes.Write(
      "INSERT OR REPLACE INTO {0} (rowid, grp, ord, {1}) "
      "SELECT rowid, 'c', 1, 'moved' FROM {0} WHERE grp = 'b' AND ord = 40");

  const auto pass =
      std::format("SELECT smolqlite_service({})", kPassTimeout.count());
  const SlowSuspects slow{notes->Get()};
  notes->Exec(pass.c_str());
  CHECK(notes->Eval(kSweep) == "'1-2'");
  CHECK(notes.Holding("note 40 of b") == 1);

  notes->Exec(pass.c_str());
  CHECK(notes->Eval(kSweep) == "'0-0'");
  CHECK(notes.Holding("note 40 of b") == 0);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("the chunks of a table that REPLACE and DELETE emptied go away") {
  const Notes notes{{kFresh, kWeek}};
  notes->Exec(R"(
    WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 30)
    INSERT INTO merged (grp, ord, body_inline)
    SELECT i, 1, printf('%d %.64c', i, 'x') FROM n)");
  notes->Service();
  REQUIRE(notes->Int("SELECT count(*) FROM _smolqlite_1_chunks") == 30);

  notes->Exec(
      "INSERT OR REPLACE INTO merged (rowid, grp, ord, body_inline) "
      "SELECT rowid, grp, 2, 'moved' FROM merged;"
      "DELETE FROM merged");
  REQUIRE(notes->Int(kDeadCount) == 0);
  notes->Service();
  CHECK(notes->Int("SELECT count(*) FROM _smolqlite_1_chunks") == 0);
}

TEST_CASE("the passes check every chunk of a large table in turn") {
  const bool counted = GENERATE(true, false);
  CAPTURE(counted);
  const Notes notes{{kFresh, kWeek}};
  notes->Exec(R"(
    WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 30)
    INSERT INTO merged (grp, ord, body_inline)
    SELECT i, 1, printf('%d %.64c', i, 'x') FROM n)");
  notes->Service();
  if (!counted) {
    notes->Exec("UPDATE _smolqlite_1_chunks SET row_count = NULL");
  }

  notes->Exec(
      "INSERT OR REPLACE INTO merged (rowid, grp, ord, body_inline) "
      "SELECT rowid, 'moved', 1, 'moved' FROM merged WHERE grp = 25");
  const auto leaked = [&] -> std::int64_t {
    return notes->Int(
        "SELECT count(*) FROM _smolqlite_1_chunks WHERE grp = 25");
  };
  notes->Service();
  REQUIRE(leaked() == 1);
  constexpr int kPasses = 5;
  for (int pass = 0; pass < kPasses; ++pass) {
    notes->Exec("UPDATE merged SET body_inline = 'again' WHERE grp = 'moved'");
    notes->Service();
  }
  CHECK(leaked() == 0);
}

TEST_CASE("new chunks don't keep the passes from checking old ones again") {
  const Notes notes{{kFresh}};
  const auto pack = [&](int first) -> void {
    constexpr int kChunks = 12;
    notes->Exec(std::format(R"(
      WITH RECURSIVE n(i) AS (SELECT {0} UNION ALL SELECT i + 1 FROM n WHERE i < {0} + {1} - 1)
      INSERT INTO merged (grp, ord, body_inline)
      SELECT i, 1, printf('%d %.64c', i, 'x') FROM n)",
                            first, kChunks)
                    .c_str());
    notes->Service();
  };
  constexpr int kStep = 100;
  constexpr int kPasses = 8;
  pack(kStep);
  pack(2 * kStep);

  notes->Exec(
      "INSERT OR REPLACE INTO merged (rowid, grp, ord, body_inline) "
      "SELECT rowid, 'moved', 1, 'moved' FROM merged WHERE grp = 100");
  for (int pass = 0; pass < kPasses; ++pass) {
    pack((3 + pass) * kStep);
  }
  CHECK(notes->Int("SELECT count(*) FROM _smolqlite_1_chunks "
                   "WHERE grp = 100") == 0);
}

TEST_CASE("a late row inside a chunk's range leaves the chunk alone") {
  const Notes notes{{kFresh, kWeek}};
  notes.Fill("note");
  notes.Write("DELETE FROM {0} WHERE ord = 20");
  notes->Service();
  const auto untouched =
      notes->Int("SELECT id FROM _smolqlite_1_chunks WHERE grp = 'a'");

  notes.Write("INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 20, 'late')");
  REQUIRE(notes->Int(kDeadCount) == 1);
  notes->Service();
  CHECK(notes->Int("SELECT id FROM _smolqlite_1_chunks WHERE grp = 'a'") ==
        untouched);
  CHECK(notes->Int(kDeadCount) == 0);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("chunks without a deleted row are left alone") {
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes->Service();
  const auto untouched =
      notes->Int("SELECT id FROM _smolqlite_1_chunks WHERE grp = 'a'");

  notes.Write("DELETE FROM {0} WHERE grp = 'b' AND ord = 20");
  notes->Service();
  CHECK(notes->Int("SELECT id FROM _smolqlite_1_chunks WHERE grp = 'a'") ==
        untouched);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("reclaiming that runs out of time resumes on the next pass") {
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes->Service();
  notes.Write("DELETE FROM {0}");

  notes->Exec("SELECT smolqlite_service(0)");
  CHECK(notes->Eval(kExtents) == "'b:0:1-40'");
  CHECK(notes->Int(kDeadCount) == 40);

  notes->Service();
  CHECK(notes->Int("SELECT count(*) FROM _smolqlite_1_chunks") == 0);
  CHECK(notes->Int(kDeadCount) == 0);
}

TEST_CASE("rolling back a reclaim restores the chunks and dead keys") {
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes->Service();
  notes.Write("DELETE FROM {0} WHERE grp = 'a' OR ord = 20");

  notes->Exec("BEGIN");
  notes->Service();
  REQUIRE(notes->Eval(kExtents) == "'b:0:1-40'");
  CHECK(notes.Mismatches() == std::nullopt);
  notes->Exec("ROLLBACK");
  CHECK(notes->Eval(kExtents) == "'a:0:1-40 b:0:1-40'");
  CHECK(notes->Int(kDeadCount) == 41);
  CHECK(notes.Mismatches() == std::nullopt);

  notes->Service();
  CHECK(notes->Eval(kExtents) == "'b:0:1-40'");
  CHECK(notes->Int(kDeadCount) == 0);
  CHECK(notes.Mismatches() == std::nullopt);
}

TEST_CASE("a dead chunk is dropped even if it cannot be decoded") {
  const Notes notes{{kFresh}};
  notes.Fill("note");
  notes->Service();
  notes->Exec("UPDATE _smolqlite_1_chunks SET data = x'00' WHERE grp = 'b'");
  notes.Write("DELETE FROM {0} WHERE grp = 'b'");

  notes->Service();
  CHECK(notes->Eval(kExtents) == "'a:0:1-40'");
  CHECK(notes.Mismatches() == std::nullopt);
}
