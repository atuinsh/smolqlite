#include <catch2/catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <ratio>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlutils/db.hpp"

namespace {

using Tier = smolqlite::sqlutils::Db::Tier;

constexpr Tier kFresh{std::chrono::milliseconds{0}, 4096, 1};

constexpr Tier kDay{std::chrono::days{1}, 4096, 1};

constexpr Tier kWeek{std::chrono::days{7}, 64UZ * 1024, 9};

constexpr Tier kSmallWeek{std::chrono::days{7}, 8192, 9};

constexpr Tier kQuarter{std::chrono::days{90}, 256UZ * 1024, 19};

constexpr std::string_view kInsertSessionsSql = R"(
WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 40)
INSERT INTO {0} (grp, ord, {1})
SELECT grp, i, format('message %d of session %s: %s', i, grp,
                      hex(zeroblob(40 + i % 7)))
  FROM n, (SELECT 'a' AS grp UNION ALL SELECT 'b'))";

constexpr std::string_view kInsertLongSessionsSql = R"(
WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 200)
INSERT INTO {0} (grp, ord, {1})
SELECT grp, i, format('message %d of session %s: %s', i, grp,
                      hex(zeroblob(40 + i % 7)))
  FROM n, (SELECT 'a' AS grp UNION ALL SELECT 'b'))";

constexpr std::string_view kInsertNewestSql = R"(
WITH RECURSIVE n(i) AS (SELECT 21 UNION ALL SELECT i + 1 FROM n WHERE i < 40)
INSERT INTO {0} (grp, ord, {1})
SELECT grp, i, format('message %d of session %s', i, grp)
  FROM n, (SELECT 'a' AS grp UNION ALL SELECT 'b'))";

class Sessions final {
 public:
  explicit Sessions(std::vector<Tier> tiers) {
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

  void Service() const { db_.Service(); }

  template <typename Rep, typename Period>
  void Pass(std::chrono::duration<Rep, Period> elapsed) const {
    db_.Exec(std::format(
                 "UPDATE _smolqlite_1_checkpoints "
                 "SET time_ms = time_ms - {0};"
                 "UPDATE _smolqlite_1_chunks "
                 "SET idle_since_ms = idle_since_ms - {0}",
                 std::chrono::duration_cast<std::chrono::milliseconds>(elapsed)
                     .count())
                 .c_str());
  }

  [[nodiscard]] auto Tiers() const -> std::string {
    return db_.Eval(R"((
      SELECT group_concat(grp || ':' || tiers, ' ' ORDER BY grp)
        FROM (SELECT grp, group_concat(tier, ',' ORDER BY first_ord) tiers
                FROM _smolqlite_1_chunks GROUP BY grp)))");
  }

  [[nodiscard]] auto Holding(std::string_view text) const -> std::int64_t {
    return db_.Int(
        std::format("SELECT count(*) FROM _smolqlite_1_chunks "
                    "WHERE instr(unzstd(substr(data, 2)), CAST('{}' AS BLOB))",
                    text));
  }

  void Exec(const char* sql) const { db_.Exec(sql); }

  [[nodiscard]] auto Int(std::string_view sql) const -> std::int64_t {
    return db_.Int(sql);
  }

  [[nodiscard]] auto Mismatches() const -> std::optional<std::string> {
    return db_.Mismatches("plain", "merged");
  }

  [[nodiscard]] auto Eval(std::string_view expr) const -> std::string {
    return db_.Eval(expr);
  }

 private:
  smolqlite::sqlutils::Db db_;
};

}  // namespace

TEST_CASE("smolqlite_service promotes a group once it is idle for a tier") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");

  sessions.Pass(kWeek.IdleTime() - std::chrono::days{1});
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");

  sessions.Pass(std::chrono::days{1});
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion waits until the group's newest row is idle") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 41, printf('%.64c', 'm'))");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0,0 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion waits for a newer row that is not packed yet") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kDay.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");

  sessions.Pass(kWeek.IdleTime() - kDay.IdleTime());
  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 41, printf('%.64c', 'm'))");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion goes ahead once the newest rows are deleted") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Write("DELETE FROM {0} WHERE grp = 'b' AND ord > 20");
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("rows that reuse the counter of deleted rows are not idle") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  REQUIRE(sessions.Tiers() == "'a:1 b:1'");

  // With the rowid as the counter, new rows take the rowids that the deleted
  // rows had, all below the counter of the week-old checkpoint.
  sessions.Write("DELETE FROM {0}");
  sessions.Service();
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  CHECK(sessions.Tiers() == "NULL");
  CHECK(sessions.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") ==
        0);
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Pass(kDay.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE(
    "rows that reuse the counter of the newest deleted rows are not idle") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  REQUIRE(sessions.Tiers() == "'a:1 b:1'");

  sessions.Write("DELETE FROM {0} WHERE ord > 20");
  sessions.Service();
  sessions.Write(kInsertNewestSql);
  sessions.Service();
  CHECK(sessions.Int(
            "SELECT count(*) FROM merged WHERE ord > 20 AND body_inline IS "
            "x''") == 0);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE(
    "rows that refill a table emptied before its first tier are not idle") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();

  sessions.Pass(kDay.IdleTime() / 2);
  sessions.Write("DELETE FROM {0}");
  sessions.Service();
  sessions.Write(kInsertSessionsSql);
  sessions.Service();

  sessions.Pass(kDay.IdleTime() / 2);
  sessions.Service();
  CHECK(sessions.Tiers() == "NULL");

  sessions.Pass(kDay.IdleTime() / 2);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE(
    "an emptied table's chunks are reclaimed after the clock was set back") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kDay.IdleTime());
  sessions.Service();
  REQUIRE(sessions.Tiers() == "'a:0,0 b:0,0'");

  sessions.Write("DELETE FROM {0}");
  sessions.Pass(-kWeek.IdleTime());
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "NULL");
}

TEST_CASE("rows that replace deleted rows between two passes are not idle") {
  const auto [remove,
              insert] = GENERATE(table<std::string_view, std::string_view>({
      {"DELETE FROM {0}", kInsertSessionsSql},
      {"DELETE FROM {0} WHERE grp = 'b'; DELETE FROM {0}", kInsertSessionsSql},
      {"DELETE FROM {0} WHERE ord > 20", kInsertNewestSql},
  }));
  CAPTURE(remove);
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  REQUIRE(sessions.Tiers() == "'a:1 b:1'");

  sessions.Write(remove);
  const auto kept = sessions.Int("SELECT count(*) FROM merged");
  sessions.Write(insert);
  sessions.Service();
  CHECK(sessions.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") ==
        kept);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE(
    "a row that takes the rowid an older checkpoint points at is not idle") {
  const Sessions sessions{{kDay, kWeek}};
  const auto insert = [&](std::string_view group) -> void {
    sessions.Write(
        std::format("INSERT INTO {{0}} (grp, ord, {{1}}) VALUES ('{}', 1, "
                    "printf('%.64c', 'o'))",
                    group));
  };
  insert("a");
  insert("b");
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  insert("c");
  sessions.Service();

  sessions.Write("DELETE FROM {0} WHERE grp IN ('b', 'c')");
  insert("d");
  sessions.Service();
  CHECK(sessions.Int("SELECT count(*) FROM merged "
                     "WHERE grp = 'd' AND body_inline IS x''") == 0);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("a row that replaces the newest one in place is not idle") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());

  sessions.Write(
      "INSERT OR REPLACE INTO {0} (rowid, grp, ord, {1}) "
      "SELECT max(rowid), 'c', 1, printf('%.64c', 'f') FROM {0}");
  sessions.Service();
  CHECK(sessions.Int("SELECT count(*) FROM merged "
                     "WHERE grp = 'c' AND body_inline IS x''") == 0);
  CHECK(sessions.Int("SELECT count(*) FROM merged "
                     "WHERE grp = 'a' AND body_inline IS x''") > 0);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("rows that reuse the rowid of a replaced row are not idle") {
  const std::string_view remove =
      GENERATE("DELETE FROM {0}", "DELETE FROM {0} WHERE grp = 'b'");
  CAPTURE(remove);
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());

  // The row that the checkpoint points at moves to a new rowid.
  sessions.Write(
      "INSERT OR REPLACE INTO {0} (grp, ord, {1}) "
      "SELECT grp, ord, printf('%.64c', 'r') FROM {0} "
      "ORDER BY rowid DESC LIMIT 1");
  sessions.Write(remove);
  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('c', 1, printf('%.64c', 'n'))");
  sessions.Service();
  CHECK(sessions.Int("SELECT count(*) FROM merged "
                     "WHERE grp = 'c' AND body_inline IS x''") == 0);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("rows that reuse the key that is the counter are not idle") {
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp NOT NULL, seq INTEGER PRIMARY KEY, body);"
      "CREATE INDEX by_grp ON t (grp, seq)");
  db.Merge("t", {
                    .Group = sqlextpp::Identifier{"grp"},
                    .Order = sqlextpp::Identifier{"seq"},
                    .Counter = sqlextpp::Identifier{"seq"},
                    .Tiers = {kWeek},
                });
  db.Exec(
      "INSERT INTO t (grp, body_inline) VALUES ('a', printf('%.64c', 'o')), "
      "('a', printf('%.64c', 'o'))");
  db.Service();
  db.Exec("UPDATE _smolqlite_1_checkpoints SET time_ms = 0");

  db.Exec(
      "DELETE FROM t;"
      "INSERT INTO t (grp, body_inline) VALUES ('b', printf('%.64c', 'n'))");
  db.Service();
  CHECK(db.Int("SELECT count(*) FROM t WHERE body_inline IS x''") == 0);
}

TEST_CASE("a table renamed with legacy_alter_table still takes writes") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();

  sessions.Exec(
      "PRAGMA legacy_alter_table = ON;"
      "ALTER TABLE merged RENAME TO renamed;"
      "DELETE FROM renamed;"
      "INSERT INTO renamed (grp, ord, body_inline) VALUES ('a', 1, 'again');");
  CHECK(sessions.Int("SELECT count(*) FROM renamed") == 1);
}

TEST_CASE("a group idle past every tier moves straight to the last one") {
  const Sessions sessions{{kFresh, kWeek, kQuarter}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kQuarter.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:2 b:2'");
  CHECK(sessions.Eval("(SELECT seq FROM sqlite_sequence "
                      "WHERE name = '_smolqlite_1_chunks')") == "6");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion that runs out of time resumes on the next pass") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  static_cast<void>(sessions.Eval("smolqlite_service(0)"));
  CHECK(sessions.Eval("(SELECT group_concat(tier, ',' ORDER BY tier) "
                      "FROM _smolqlite_1_chunks)") == "'0,0,0,1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Service();
  CHECK(sessions.Eval("(SELECT group_concat(tier, ',' ORDER BY tier) "
                      "FROM _smolqlite_1_chunks)") == "'1,1,1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion cut short by time keeps a group due for the last tier") {
  const Sessions sessions{{kFresh, kWeek, kQuarter}};
  sessions.Write(kInsertLongSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime() - std::chrono::days{1});
  sessions.Service();
  sessions.Pass(kQuarter.IdleTime() - kWeek.IdleTime() + std::chrono::days{1});
  static_cast<void>(sessions.Eval("smolqlite_service(0)"));
  CHECK(sessions.Eval("(SELECT group_concat(DISTINCT tier ORDER BY tier) "
                      "FROM _smolqlite_1_chunks)") == "'0,2'");

  sessions.Service();
  CHECK(sessions.Tiers() == "'a:2,2 b:2'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion leaves chunks already in its tier alone") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  const auto promoted =
      sessions.Eval("(SELECT id FROM _smolqlite_1_chunks WHERE grp = 'a')");

  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) "
      "VALUES ('a', 0, printf('%.64c', 'b')), ('a', 41, printf('%.64c', 'a'))");
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1,1,1 b:1'");
  CHECK(sessions.Eval("(SELECT id FROM _smolqlite_1_chunks "
                      "WHERE grp = 'a' AND first_ord = 1)") == promoted);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion splits a group into chunks of the tier's size") {
  const Sessions sessions{{kFresh, kSmallWeek}};
  sessions.Write(kInsertLongSessionsSql);
  sessions.Service();
  const auto fresh =
      sessions.Int("SELECT count(*) FROM _smolqlite_1_chunks WHERE grp = 'a'");
  sessions.Pass(kSmallWeek.IdleTime());
  sessions.Service();
  const auto promoted = sessions.Int(
      "SELECT count(*) FROM _smolqlite_1_chunks WHERE grp = 'a' AND tier = 1");
  CHECK(sessions.Int("SELECT count(*) FROM _smolqlite_1_chunks "
                     "WHERE tier = 0") == 0);
  CHECK(promoted > 1);
  CHECK(promoted < fresh);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion refuses a group whose chunks overlap") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Exec(
      "INSERT INTO _smolqlite_1_chunks "
      "(grp, first_ord, last_ord, tier, idle_since_ms, data) "
      "VALUES ('a', 10, 12, 1, 0, x'')");
  sessions.Pass(kWeek.IdleTime());
  CHECK_THROWS_WITH(sessions.Service(),
                    "a group's chunk ranges overlap at order 10");
  CHECK(sessions.Tiers() == "'a:0,1,0 b:0,0'");
}

TEST_CASE("promotion drops the bytes of deleted and overwritten rows") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Write(
      "UPDATE {0} SET {1} = 'deleted secret' WHERE grp = 'a' AND ord = 5");
  sessions.Write(
      "UPDATE {0} SET {1} = 'overwritten secret' WHERE grp = 'b' AND ord = 9");
  sessions.Service();
  sessions.Write("DELETE FROM {0} WHERE grp = 'a' AND ord = 5");
  sessions.Write(
      "UPDATE {0} SET {1} = printf('%.64c', 'r') WHERE grp = 'b' AND ord = 9");
  CHECK(sessions.Holding("secret") == 2);

  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Holding("secret") == 0);
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Eval("(SELECT count(*) FROM _smolqlite_1_dead)") == "0");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("a key whose entry promotion dropped packs again") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Write("DELETE FROM {0} WHERE grp = 'a' AND ord = 1");
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");

  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 1, printf('%.64c', 'w'))");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,1 b:1'");
  CHECK(sessions.Eval("(SELECT body_inline FROM merged "
                      "WHERE grp = 'a' AND ord = 1)") == "X''");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Write("DELETE FROM {0} WHERE grp = 'a' AND ord = 1");
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Eval("(SELECT count(*) FROM _smolqlite_1_dead)") == "0");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion keeps rows it cannot pack readable") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Write("UPDATE {0} SET {1} = NULL WHERE ord = 20");
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Write("UPDATE {0} SET {1} = 'late text' WHERE ord = 20");
  sessions.Service();
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("older chunk tables stay readable and upgrade transactionally") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Exec(
      "DROP INDEX _smolqlite_1_chunks_tier;"
      "ALTER TABLE _smolqlite_1_chunks DROP COLUMN idle_since_ms;"
      "UPDATE _smolqlite_1_checkpoints SET time_ms = 1");
  const auto upgraded = [&] -> bool {
    return sessions.Int(
               "SELECT count(*) FROM pragma_table_info('_smolqlite_1_chunks') "
               "WHERE name = 'idle_since_ms'") == 1;
  };
  REQUIRE_FALSE(upgraded());
  CHECK(sessions.Mismatches() == std::nullopt);
  sessions.Exec("BEGIN");
  sessions.Service();
  CHECK(upgraded());
  sessions.Exec("ROLLBACK");
  CHECK_FALSE(upgraded());
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Service();
  CHECK(upgraded());
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("rolling back a promotion restores both chunks and dead keys") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Write("DELETE FROM {0} WHERE ord = 2");
  sessions.Pass(kWeek.IdleTime());
  sessions.Exec("BEGIN");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Int("SELECT count(*) FROM _smolqlite_1_dead") == 0);
  CHECK(sessions.Mismatches() == std::nullopt);
  sessions.Exec("ROLLBACK");
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");
  CHECK(sessions.Int("SELECT count(*) FROM _smolqlite_1_dead") == 2);
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion matches sparse markers and preserves text and blobs") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES "
      "('g', -1, 'first ' || printf('%.256c', 'f')), ('g', 1, x''), ('g', 2, "
      "x'00ff'), "
      "('g', 3, ''), ('g', 4, 'last')");
  sessions.Service();
  sessions.Write(
      "INSERT OR REPLACE INTO {0} (grp, ord, {1}) "
      "VALUES ('g', -1, printf('%.256c', 'r'))");
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'g:1'");
  CHECK(sessions.Holding("first") == 0);
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion rejects invalid source ranges before retiring chunks") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  SECTION("overlap between two sources, even on a short pass") {
    sessions.Exec(
        "UPDATE _smolqlite_1_chunks SET first_ord = 2 "
        "WHERE grp = 'a' AND first_ord > 1");
    CHECK_THROWS_WITH(sessions.Exec("SELECT smolqlite_service(0)"),
                      "a group's chunk ranges overlap at order 2");
  }
  SECTION("reversed range") {
    sessions.Exec("UPDATE _smolqlite_1_chunks SET last_ord = 0 WHERE id = 1");
    CHECK_THROWS_WITH(sessions.Service(), "a chunk's order range is reversed");
  }
  SECTION("first order differs from the encoded chunk") {
    sessions.Exec("UPDATE _smolqlite_1_chunks SET first_ord = 0 WHERE id = 1");
    CHECK_THROWS_WITH(sessions.Service(),
                      "chunk 1 does not match its order range");
  }
  SECTION("last order differs from the encoded chunk") {
    sessions.Exec(
        "UPDATE _smolqlite_1_chunks SET last_ord = last_ord - 1 WHERE id = 1");
    CHECK_THROWS_WITH(sessions.Service(),
                      "chunk 1 does not match its order range");
  }
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");
}

TEST_CASE("a service deadline is shared across columns and tiers") {
  const smolqlite::sqlutils::Db db;
  std::ranges::for_each(
      std::array{"a", "b"}, [&](std::string_view table) -> void {
        db.CreateTable(table);
        db.Merge(table, {kFresh, kWeek});
        db.Exec(std::format("INSERT INTO {} (grp, ord, body_inline) "
                            "VALUES ('g', 1, printf('%.64c', 'h'))",
                            table)
                    .c_str());
      });
  db.Service();
  std::ranges::for_each(std::array{1, 2}, [&](int index) -> void {
    db.Exec(std::format("UPDATE _smolqlite_{0}_checkpoints SET time_ms = 1;"
                        "UPDATE _smolqlite_{0}_chunks SET idle_since_ms = 1",
                        index)
                .c_str());
  });
  db.Exec("SELECT smolqlite_service(0)");
  constexpr std::string_view kPromoted =
      "SELECT (SELECT tier FROM _smolqlite_1_chunks) + "
      "(SELECT tier FROM _smolqlite_2_chunks)";
  CHECK(db.Int(kPromoted) == 1);
  db.Service();
  CHECK(db.Int(kPromoted) == 2);
}

TEST_CASE("an intermediate promotion preserves age for the last tier") {
  const Sessions sessions{{kFresh, kWeek, kQuarter}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime());
  sessions.Service();
  REQUIRE(sessions.Tiers() == "'a:1 b:1'");
  sessions.Pass(kQuarter.IdleTime() - kWeek.IdleTime());
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:2 b:2'");
  CHECK(sessions.Mismatches() == std::nullopt);
}
