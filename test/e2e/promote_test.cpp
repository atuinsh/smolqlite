#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sqlutils/db.hpp"

namespace {

using Tier = smolqlite::sqlutils::Db::Tier;

constexpr Tier kFresh = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

constexpr Tier kDay = {
    .IdleTime = std::chrono::days{1},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

constexpr Tier kWeek = {
    .IdleTime = std::chrono::days{7},
    .ChunkSizeBytes = 64UZ * 1024,
    .Level = 9,
};

constexpr Tier kSmallWeek = {
    .IdleTime = std::chrono::days{7},
    .ChunkSizeBytes = 8192,
    .Level = 9,
};

constexpr Tier kQuarter = {
    .IdleTime = std::chrono::days{90},
    .ChunkSizeBytes = 256UZ * 1024,
    .Level = 19,
};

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

class Sessions final {
 public:
  explicit Sessions(std::vector<Tier> tiers) {
    db_.CreateTable("merged");
    db_.CreateTable("plain");
    db_.Merge("merged", std::move(tiers));
  }

  void Write(std::string_view sql) const {
    for (const auto& [table, body] :
         {std::pair{"merged", "body_inline"}, std::pair{"plain", "body"}}) {
      db_.Exec(std::vformat(sql, std::make_format_args(table, body)).c_str());
    }
  }

  void Service() const { db_.Service(); }

  void Pass(std::chrono::milliseconds elapsed) const {
    db_.Exec(std::format("UPDATE _smolqlite_1_checkpoints "
                         "SET time_ms = time_ms - {0};"
                         "UPDATE _smolqlite_1_chunks "
                         "SET idle_since_ms = idle_since_ms - {0}",
                         elapsed.count())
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

  sessions.Pass(kWeek.IdleTime - std::chrono::days{1});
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
  sessions.Pass(kWeek.IdleTime);
  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 41, 'one more message')");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0,0 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Pass(kWeek.IdleTime);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion waits for a newer row that is not packed yet") {
  const Sessions sessions{{kDay, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kDay.IdleTime);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");

  sessions.Pass(kWeek.IdleTime - kDay.IdleTime);
  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 41, 'one more message')");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Pass(kWeek.IdleTime);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion goes ahead once the newest rows are deleted") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Write("DELETE FROM {0} WHERE grp = 'b'");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,0 b:0,0'");

  sessions.Pass(kWeek.IdleTime);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("a group idle past every tier moves straight to the last one") {
  const Sessions sessions{{kFresh, kWeek, kQuarter}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kQuarter.IdleTime);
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
  sessions.Pass(kWeek.IdleTime);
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
  sessions.Pass(kWeek.IdleTime - std::chrono::days{1});
  sessions.Service();
  sessions.Pass(kQuarter.IdleTime - kWeek.IdleTime + std::chrono::days{1});
  static_cast<void>(sessions.Eval("smolqlite_service(0)"));
  CHECK(sessions.Eval("(SELECT group_concat(DISTINCT tier ORDER BY tier) "
                      "FROM _smolqlite_1_chunks)") == "'0,1,2'");

  sessions.Service();
  CHECK(sessions.Tiers() == "'a:2,2 b:2'");
  CHECK(sessions.Mismatches() == std::nullopt);
}

TEST_CASE("promotion leaves chunks already in its tier alone") {
  const Sessions sessions{{kFresh, kWeek}};
  sessions.Write(kInsertSessionsSql);
  sessions.Service();
  sessions.Pass(kWeek.IdleTime);
  sessions.Service();
  const auto promoted =
      sessions.Eval("(SELECT id FROM _smolqlite_1_chunks WHERE grp = 'a')");

  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) "
      "VALUES ('a', 0, 'one message before'), ('a', 41, 'one message after')");
  sessions.Service();
  sessions.Pass(kWeek.IdleTime);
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
  sessions.Pass(kSmallWeek.IdleTime);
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
  sessions.Pass(kWeek.IdleTime);
  CHECK_THROWS_WITH(
      sessions.Service(),
      "a group's chunks overlap: order 10 is in a chunk being promoted and "
      "inside the range of a chunk already in a higher tier");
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
      "UPDATE {0} SET {1} = 'replacement' WHERE grp = 'b' AND ord = 9");
  CHECK(sessions.Holding("secret") == 2);

  sessions.Pass(kWeek.IdleTime);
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
  sessions.Pass(kWeek.IdleTime);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");

  sessions.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('a', 1, 'written again')");
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:0,1 b:1'");
  CHECK(sessions.Eval("(SELECT body_inline FROM merged "
                      "WHERE grp = 'a' AND ord = 1)") == "X''");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Write("DELETE FROM {0} WHERE grp = 'a' AND ord = 1");
  sessions.Pass(kWeek.IdleTime);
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
  sessions.Pass(kWeek.IdleTime);
  sessions.Service();
  CHECK(sessions.Tiers() == "'a:1 b:1'");
  CHECK(sessions.Mismatches() == std::nullopt);

  sessions.Write("UPDATE {0} SET {1} = 'late text' WHERE ord = 20");
  sessions.Service();
  CHECK(sessions.Mismatches() == std::nullopt);
}
