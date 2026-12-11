#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kTier = {
    .IdleTime = std::chrono::days{1},
    .ChunkSizeBytes = 4096,
    .Level = 3,
};

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    .IdleTime = std::chrono::milliseconds{0},
    .ChunkSizeBytes = 4096,
    .Level = 1,
};

class Messages final {
 public:
  Messages() {
    db_.CreateTable("merged");
    db_.CreateTable("plain");
  }

  void Merge() {
    db_.Merge("merged", {kTier});
    body_ = "body_inline";
  }

  void Write(std::string_view sql) const {
    for (const auto& [table, body] :
         {std::pair{"merged", body_}, std::pair{"plain", "body"}}) {
      db_.Exec(std::vformat(sql, std::make_format_args(table, body)).c_str());
    }
  }

  void Service() const { db_.Service(); }

  void PassOneDay() const {
    db_.Exec(
        "UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - 86400000");
  }

  [[nodiscard]] auto Mismatches() const -> std::optional<std::string> {
    return db_.Mismatches("plain", "merged");
  }

  [[nodiscard]] auto Packed() const -> std::string {
    return db_.Eval(R"((
      SELECT group_concat(grp || ':' || packed, ' ' ORDER BY grp)
        FROM (SELECT grp, count(*) FILTER (WHERE body_inline IS x'') packed
                FROM merged GROUP BY grp)))");
  }

  [[nodiscard]] auto Eval(std::string_view expr) const -> std::string {
    return db_.Eval(expr);
  }

 private:
  smolqlite::sqlutils::Db db_;
  const char* body_ = "body";
};

}  // namespace

TEST_CASE("a merged table packs idle groups and reads like a plain table") {
  Messages messages;
  messages.Write(R"(
    WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 200)
    INSERT INTO {0} (grp, ord, {1})
    SELECT grp, i, format('message %d of the %s session', i, grp)
      FROM n, (SELECT 'idle' AS grp UNION ALL SELECT 'busy'))");
  messages.Write(R"(
    INSERT INTO {0} (grp, ord, {1})
    VALUES ('idle', 201, x'00ff'), ('idle', 202, ''),
           ('idle', 203, NULL), ('idle', 204, 42))");

  messages.Merge();
  messages.Service();
  CHECK(messages.Packed() == "'busy:0 idle:0'");
  CHECK(messages.Mismatches() == std::nullopt);

  messages.PassOneDay();
  messages.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('busy', 201, 'still here')");
  messages.Service();
  CHECK(messages.Packed() == "'busy:0 idle:202'");
  CHECK(messages.Mismatches() == std::nullopt);
  CHECK(messages.Eval("(SELECT count(*) > 1 FROM _smolqlite_1_chunks)") == "1");
  CHECK(messages.Eval("(SELECT sum(octet_length(data)) FROM "
                      "_smolqlite_1_chunks) < (SELECT sum(octet_length(body)) "
                      "FROM plain WHERE grp = 'idle')") == "1");

  messages.Write(
      "UPDATE {0} SET {1} = 'edited' WHERE grp = 'idle' AND ord = 7");
  messages.Write("DELETE FROM {0} WHERE grp = 'idle' AND ord = 8");
  messages.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('idle', 205, 'resumed')");
  messages.Service();
  CHECK(messages.Packed() == "'busy:0 idle:200'");
  CHECK(messages.Mismatches() == std::nullopt);

  messages.PassOneDay();
  messages.Service();
  CHECK(messages.Packed() == "'busy:201 idle:201'");
  CHECK(messages.Mismatches() == std::nullopt);
}

TEST_CASE("a merged table takes a conflict clause at a key already dead") {
  const std::string mode = GENERATE("ABORT", "FAIL", "ROLLBACK");
  CAPTURE(mode);
  Messages messages;
  messages.Merge();
  messages.Write("INSERT INTO {0} (grp, ord, {1}) VALUES ('g', 1, x'')");
  messages.Write("UPDATE {0} SET {1} = 'first'");
  messages.Write("UPDATE {0} SET {1} = x''");
  messages.Write(std::format("UPDATE OR {} {{0}} SET {{1}} = 'second'", mode));
  CHECK(messages.Mismatches() == std::nullopt);
}

TEST_CASE("smolqlite_service packs past a merged table that was dropped") {
  const bool recreated = GENERATE(false, true);
  CAPTURE(recreated);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("dropped");
  db.CreateTable("kept");
  db.Exec("INSERT INTO kept (grp, ord, body) VALUES ('g', 1, 'packed')");
  db.Merge("dropped", {kPackAll});
  db.Merge("kept", {kPackAll});
  db.Exec("DROP TABLE dropped");
  if (recreated) {
    db.CreateTable("dropped");
    db.Exec("INSERT INTO dropped (grp, ord, body) VALUES ('g', 1, 'plain')");
  }

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM kept)") == "X''");
  CHECK(db.Eval("(SELECT body FROM kept)") == "'packed'");
  if (recreated) {
    CHECK(db.Eval("(SELECT body FROM dropped)") == "'plain'");
  }
}
