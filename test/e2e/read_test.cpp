#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "smolqlite/fxns/column.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"

namespace {

using Options = smolqlite::fxns::MergeColumn::Options;

constexpr smolqlite::Tier kPackAll{std::chrono::milliseconds{0},
                                   smolqlite::Tier::kMinSizeBytes, 1};

constexpr int kBodyRepeats = 64;

[[nodiscard]] auto Body(std::string_view name) -> std::string {
  return std::views::repeat(name, kBodyRepeats) | std::views::join |
         std::ranges::to<std::string>();
}

[[nodiscard]] auto Quoted(std::string_view name) -> std::string {
  return std::format("'{}'", Body(name));
}

}  // namespace

TEST_CASE("_smolqlite_read returns the inline value when there is one") {
  const auto quoted = GENERATE(as<std::string_view>{}, "'inline'", "''");
  const smolqlite::sqlutils::Db db;
  CHECK(db.Eval(std::format("_smolqlite_read(1, {}, 'g', 1)", quoted)) ==
        quoted);
}

TEST_CASE("_smolqlite_read returns x'' for a key it cannot look up") {
  const auto key = GENERATE(as<std::string_view>{}, "NULL, 1", "'g', NULL",
                            "'g', 1.0", "'g', 1.5", "'g', '1'", "'g', x'31'");
  CAPTURE(key);

  // Coercing a non-integer order to 1 would return the packed row.
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, printf('%.64c', 'p'))");
  db.Merge("t", {kPackAll});
  db.Service();
  REQUIRE(db.Eval("_smolqlite_read(1, x'', 'g', 1) = printf('%.64c', 'p')") ==
          "1");
  CHECK(db.Eval(std::format("_smolqlite_read(1, x'', {})", key)) == "X''");
}

TEST_CASE("a generated column can read earlier chunks while packing") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES "
      "('a', 1, zeroblob(4096)), ('a', 2, printf('%.64c', 's')), (x'61', 1, "
      "printf('%.64c', 't'))");
  db.Merge("t", {kPackAll});

  // Index maintenance reads the newly packed body and the first row of
  // group 'a'. The latter can belong to another chunk or another group.
  db.Exec(
      "CREATE INDEX by_body ON t(body, CASE WHEN body_inline IS x'' "
      "THEN _smolqlite_read(1, x'', 'a', 1) END)");
  db.Service();

  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 3);
  CHECK(db.Eval("(SELECT integrity_check FROM pragma_integrity_check)") ==
        "'ok'");
}

TEST_CASE("a statement alternating between groups reads each row's own chunk") {
  const std::size_t cache_size_bytes =
      GENERATE(0UZ, Options::kDefaultCacheSizeBytes);
  const auto [first, second] =
      GENERATE(table<std::string_view, std::string_view>({
          {"'a'", "'b'"},
          {"4607182418800017408", "1.0"},
          {"x'6101'", "x'6102'"},
          {"'a'", "x'61'"},
      }));
  CAPTURE(cache_size_bytes, first, second);
  const smolqlite::sqlutils::Db db;
  for (const std::string_view table : {"merged", "plain"}) {
    db.CreateTable(table);
    db.Exec(std::format(R"(
      WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 100)
      INSERT INTO {0} (grp, ord, body)
      SELECT grp, i, format('message %d of group %s', i, grp)
        FROM n, (SELECT {1} AS grp UNION ALL SELECT {2})
       ORDER BY i, grp)",
                        table, first, second)
                .c_str());
  }

  db.Merge("merged", Options{
                         .Group = sqlextpp::Identifier{"grp"},
                         .Order = sqlextpp::Identifier{"ord"},
                         .Tiers = {kPackAll},
                         .CacheSizeBytes = cache_size_bytes,
                     });
  db.Service();

  REQUIRE(db.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") ==
          200);
  REQUIRE(db.Int("SELECT count(DISTINCT first_ord) < count(*) "
                 "FROM _smolqlite_1_chunks") == 1);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("a statement paused across a rollback reads a reused chunk id anew") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.Exec(std::format("INSERT INTO merged (grp, ord, body) VALUES ('a', 1, {})",
                      Quoted("a1"))
              .c_str());
  db.Merge("merged", {kPackAll});
  db.Exec("CREATE TABLE keys (grp); INSERT INTO keys VALUES ('a'), ('b')");

  db.Exec("BEGIN");
  db.Service();
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare(
      "SELECT m.body FROM keys CROSS JOIN merged AS m "
      "ON m.grp = keys.grp AND m.ord = 1");
  auto read = query.Open();
  REQUIRE(read.Step());
  REQUIRE(read.Text(0) == Body("a1"));
  db.Exec("ROLLBACK");

  db.Exec("DELETE FROM merged");
  db.Exec(std::format(
              "INSERT INTO merged (grp, ord, body_inline) VALUES ('b', 1, {})",
              Quoted("b1"))
              .c_str());
  db.Service();
  REQUIRE(db.Int("SELECT id FROM _smolqlite_1_chunks WHERE grp = 'b'") == 1);

  REQUIRE(read.Step());
  CHECK(read.Text(0) == Body("b1"));
}

TEST_CASE("a statement paused across a pack pass reads the rows it packed") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.Exec(std::format("INSERT INTO merged (grp, ord, body) VALUES ('a', 1, {})",
                      Quoted("a1"))
              .c_str());
  db.Merge("merged", {kPackAll});
  db.Service();
  db.Exec(std::format(
              "INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 2, {})",
              Quoted("a2"))
              .c_str());
  db.Exec("CREATE TABLE keys (ord); INSERT INTO keys VALUES (1), (2)");

  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare(
      "SELECT m.body FROM keys CROSS JOIN merged AS m "
      "ON m.grp = 'a' AND m.ord = keys.ord");
  auto read = query.Open();
  REQUIRE(read.Step());
  REQUIRE(read.Text(0) == Body("a1"));

  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") == 2);

  REQUIRE(read.Step());
  CHECK(read.Text(0) == Body("a2"));
}

TEST_CASE("a read sees chunks another connection packed since its last read") {
  const smolqlite::sqlutils::Db reader{"file:/read_test?vfs=memdb"};
  const smolqlite::sqlutils::Db writer{"file:/read_test?vfs=memdb"};
  reader.CreateTable("merged");
  reader.Merge("merged", {kPackAll});
  reader.Exec(
      std::format(
          "INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 1, {})",
          Quoted("a1"))
          .c_str());
  reader.Service();
  REQUIRE(reader.Eval("(SELECT body FROM merged WHERE ord = 1)") ==
          Quoted("a1"));

  writer.Exec(
      std::format(
          "INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 2, {})",
          Quoted("a2"))
          .c_str());
  writer.Service();
  REQUIRE(reader.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") ==
          2);

  CHECK(reader.Eval("(SELECT body FROM merged WHERE ord = 2)") == Quoted("a2"));
}

TEST_CASE("a read sees chunks its own transaction packed since its last read") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.Merge("merged", {kPackAll});
  db.Exec(std::format(
              "INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 1, {})",
              Quoted("a1"))
              .c_str());
  db.Service();

  db.Exec("BEGIN");
  REQUIRE(db.Eval("(SELECT body FROM merged WHERE ord = 1)") == Quoted("a1"));
  db.Exec(std::format(
              "INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 2, {})",
              Quoted("a2"))
              .c_str());
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") == 2);

  CHECK(db.Eval("(SELECT body FROM merged WHERE ord = 2)") == Quoted("a2"));
  db.Exec("COMMIT");
}

TEST_CASE("a read after a rollback misses the chunks the rollback removed") {
  const auto [begin, rollback] = GENERATE(table<const char*, const char*>({
      {"SAVEPOINT s", "ROLLBACK TO s"},
      {"BEGIN", "ROLLBACK"},
  }));
  CAPTURE(begin, rollback);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.Merge("merged", {kPackAll});
  db.Exec("INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 1, x'')");

  db.Exec(begin);
  db.Exec("UPDATE merged SET body_inline = printf('%.64c', 'x')");
  db.Service();
  REQUIRE(db.Eval("(SELECT body_inline FROM merged)") == "X''");
  REQUIRE(db.Eval("(SELECT body = printf('%.64c', 'x') FROM merged)") == "1");
  db.Exec(rollback);

  CHECK(db.Eval("(SELECT body FROM merged)") == "X''");
}

TEST_CASE(
    "a statement paused across a savepoint rollback misses the chunks the "
    "rollback removed") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.Merge("merged", {kPackAll});
  db.Exec(
      "INSERT INTO merged (grp, ord, body_inline) VALUES ('a', 1, x''), "
      "('a', 2, x'')");
  db.Exec("CREATE TABLE keys (ord); INSERT INTO keys VALUES (1), (2)");

  db.Exec("SAVEPOINT s");
  db.Exec("UPDATE merged SET body_inline = printf('%.64c', 'x')");
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 1);
  auto query = sqlextpp::Sqlite3{db.Get()}.Prepare(
      "SELECT quote(m.body) FROM keys CROSS JOIN merged AS m "
      "ON m.grp = 'a' AND m.ord = keys.ord");
  auto read = query.Open();
  REQUIRE(read.Step());
  REQUIRE(read.Text(0) != "X''");
  db.Exec("ROLLBACK TO s");

  REQUIRE(read.Step());
  CHECK(read.Text(0) == "X''");
}

TEST_CASE("a transaction that ran a pack pass reads back every packed row") {
  const std::size_t cache_size_bytes =
      GENERATE(0UZ, Options::kDefaultCacheSizeBytes);
  CAPTURE(cache_size_bytes);
  const smolqlite::sqlutils::Db db;
  for (const std::string_view table : {"merged", "plain"}) {
    db.CreateTable(table);
    db.Exec(std::format(R"(
      WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 100)
      INSERT INTO {} (grp, ord, body)
      SELECT grp, i, printf('%d %.64c', i, grp)
        FROM n, (SELECT 'a' AS grp UNION ALL SELECT 'b')
       ORDER BY i, grp)",
                        table)
                .c_str());
  }

  db.Merge("merged", Options{
                         .Group = sqlextpp::Identifier{"grp"},
                         .Order = sqlextpp::Identifier{"ord"},
                         .Tiers = {kPackAll},
                         .CacheSizeBytes = cache_size_bytes,
                     });
  db.Exec("BEGIN");
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") ==
          200);

  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
  db.Exec("COMMIT");
}

TEST_CASE("a read decodes a chunk again when a rollback restores its bytes") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.CreateTable("other");
  db.Exec(
      "INSERT INTO merged (grp, ord, body) VALUES ('a', 1, printf('%.64c', "
      "'x'))");
  db.Exec(
      "INSERT INTO other (grp, ord, body) VALUES ('a', 1, printf('%.64c', "
      "'y'))");
  for (const std::string_view table : {"merged", "other"}) {
    db.Merge(table, {kPackAll});
  }
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 1);
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_2_chunks") == 1);

  db.Exec("SAVEPOINT s");
  db.Exec(
      "UPDATE _smolqlite_1_chunks SET data = (SELECT data FROM "
      "_smolqlite_2_chunks)");
  db.Service();
  REQUIRE(db.Eval("(SELECT body = printf('%.64c', 'y') FROM merged)") == "1");
  db.Exec("ROLLBACK TO s");

  CHECK(db.Eval("(SELECT body = printf('%.64c', 'x') FROM merged)") == "1");
}

TEST_CASE("a packed read reports the chunk and the invalid frame size") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("merged");
  db.Exec(
      "INSERT INTO merged (grp, ord, body) VALUES ('a', 1, printf('%.64c', "
      "'x'))");
  db.Merge("merged", {kPackAll});
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM _smolqlite_1_chunks") == 1);

  SECTION("oversized content") {
    // Format 1, Zstd magic, single-segment header with a little-endian
    // content size of 64 MiB + 1. Reject the size before decoding any blocks.
    db.Exec("UPDATE _smolqlite_1_chunks SET data = x'0128b52ffda001000004'");
    CHECK_THROWS_WITH(
        db.Eval("(SELECT body FROM merged)"),
        "chunk 1 of _smolqlite_1_chunks is too large to read: "
        "it decodes to 67108865 bytes, over the 67108864 byte limit");
  }
  SECTION("unknown content size") {
    // Format 1, Zstd magic, no content size, minimum window, empty final block.
    db.Exec("UPDATE _smolqlite_1_chunks SET data = x'0128b52ffd0000010000'");
    CHECK_THROWS_WITH(db.Eval("(SELECT body FROM merged)"),
                      "chunk 1 of _smolqlite_1_chunks is corrupt: "
                      "zstd frame does not record its decompressed size");
  }
}
