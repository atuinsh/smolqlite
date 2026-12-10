#include <catch2/catch_amalgamated.hpp>

#include <format>
#include <string>
#include <string_view>
#include <utility>

#include "e2e/extension.hpp"
#include "sqlextpp/testing/db.hpp"

namespace {

/// A merged table beside a plain copy that receives the same writes.
class Messages final {
 public:
  Messages() {
    smolqlite::e2e::LoadExtension(db_);
    for (const std::string_view table : {"merged", "plain"}) {
      db_.Exec(std::format("CREATE TABLE {} (session TEXT NOT NULL, "
                           "idx INTEGER NOT NULL, body, UNIQUE (session, idx))",
                           table)
                   .c_str());
    }
  }

  void Merge() {
    db_.Exec(R"(SELECT smolqlite_column('merged', 'body', '{
      "group": "session",
      "order": "idx",
      "tiers": [{"idle_time_ms": 86400000, "chunk_size_bytes": 4096, "level": 3}]
    }'))");
    body_ = "body_inline";
  }

  /// Run `sql` on both tables, with `{0}` as the table and `{1}` as the column
  /// that stores `body`.
  void Write(std::string_view sql) const {
    for (const auto& [table, body] :
         {std::pair{"merged", body_}, std::pair{"plain", "body"}}) {
      db_.Exec(std::vformat(sql, std::make_format_args(table, body)).c_str());
    }
  }

  void Service() const { db_.Exec("SELECT smolqlite_service(60000)"); }

  void PassOneDay() const {
    db_.Exec(
        "UPDATE _smolqlite_1_checkpoints SET time_ms = time_ms - 86400000");
  }

  /// The rows that read differently from the plain copy, or `NULL`.
  [[nodiscard]] auto Mismatches() const -> std::string {
    return db_.Eval(R"((
      WITH m AS (SELECT session, idx, quote(body) FROM merged),
           p AS (SELECT session, idx, quote(body) FROM plain)
      SELECT group_concat(DISTINCT session || '/' || idx)
        FROM (SELECT * FROM (SELECT * FROM m EXCEPT SELECT * FROM p)
              UNION ALL
              SELECT * FROM (SELECT * FROM p EXCEPT SELECT * FROM m))))");
  }

  /// How many of each session's rows are packed, such as `'busy:0 idle:9'`.
  [[nodiscard]] auto Packed() const -> std::string {
    return db_.Eval(R"((
      SELECT group_concat(session || ':' || packed, ' ' ORDER BY session)
        FROM (SELECT session, count(*) FILTER (WHERE body_inline IS x'') packed
                FROM merged GROUP BY session)))");
  }

  [[nodiscard]] auto Eval(std::string_view expr) const -> std::string {
    return db_.Eval(expr);
  }

 private:
  sqlextpp::testing::Db db_;
  const char* body_ = "body";
};

}  // namespace

TEST_CASE("a merged table packs idle groups and reads like a plain table") {
  Messages messages;
  messages.Write(R"(
    WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 200)
    INSERT INTO {0} (session, idx, {1})
    SELECT session, i, format('message %d of the %s session', i, session)
      FROM n, (SELECT 'idle' AS session UNION ALL SELECT 'busy'))");
  messages.Write(R"(
    INSERT INTO {0} (session, idx, {1})
    VALUES ('idle', 201, x'00ff'), ('idle', 202, ''),
           ('idle', 203, NULL), ('idle', 204, 42))");

  messages.Merge();
  messages.Service();
  CHECK(messages.Packed() == "'busy:0 idle:0'");
  CHECK(messages.Mismatches() == "NULL");

  messages.PassOneDay();
  messages.Write(
      "INSERT INTO {0} (session, idx, {1}) VALUES ('busy', 201, 'still here')");
  messages.Service();
  CHECK(messages.Packed() == "'busy:0 idle:202'");
  CHECK(messages.Mismatches() == "NULL");
  CHECK(messages.Eval("(SELECT count(*) > 1 FROM _smolqlite_1_chunks)") == "1");
  CHECK(messages.Eval("(SELECT sum(octet_length(data)) FROM "
                      "_smolqlite_1_chunks) < (SELECT sum(octet_length(body)) "
                      "FROM plain WHERE session = 'idle')") == "1");

  messages.Write(
      "UPDATE {0} SET {1} = 'edited' WHERE session = 'idle' AND idx = 7");
  messages.Write("DELETE FROM {0} WHERE session = 'idle' AND idx = 8");
  messages.Write(
      "INSERT INTO {0} (session, idx, {1}) VALUES ('idle', 205, 'resumed')");
  messages.Service();
  CHECK(messages.Packed() == "'busy:0 idle:200'");
  CHECK(messages.Mismatches() == "NULL");

  messages.PassOneDay();
  messages.Service();
  CHECK(messages.Packed() == "'busy:201 idle:201'");
  CHECK(messages.Mismatches() == "NULL");
}
