#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "sqlextpp/sql3/identifier.hpp"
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

constexpr std::string_view kPacked = "printf('%.64c', 'p')";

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

TEST_CASE("smolqlite_service packs a merged table after a rename") {
  const std::string counter = GENERATE("rowid", "ord");
  const auto [rename, merged, columns, inline_column] =
      GENERATE(table<std::string, std::string, std::string, std::string>({
          {R"(ALTER TABLE t RENAME TO "t 2")", R"("t 2")",
           "grp, ord, body_inline", "body_inline"},
          {"ALTER TABLE t RENAME COLUMN body_inline TO raw", "t",
           "grp, ord, raw", "raw"},
          {R"(ALTER TABLE t RENAME COLUMN grp TO "g""x")", "t",
           R"("g""x", ord, body_inline)", "body_inline"},
          {"ALTER TABLE t RENAME COLUMN ord TO [o r]", "t",
           R"(grp, "o r", body_inline)", "body_inline"},
      }));
  CAPTURE(counter, rename);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.CreateTable("kept");
  db.Merge("t", {
                    .Group = sqlextpp::Identifier{"grp"},
                    .Order = sqlextpp::Identifier{"ord"},
                    .Counter = sqlextpp::Identifier{counter},
                    .Tiers = {kPackAll},
                });
  db.Merge("kept", {kPackAll});
  db.Exec(rename.c_str());
  db.Exec(std::format("INSERT INTO {} ({}) VALUES ('g', 1, {})", merged,
                      columns, kPacked)
              .c_str());
  db.Exec(std::format(
              "INSERT INTO kept (grp, ord, body_inline) VALUES ('g', 1, {})",
              kPacked)
              .c_str());

  db.Service();
  CHECK(db.Eval(std::format("(SELECT {} FROM {})", inline_column, merged)) ==
        "X''");
  CHECK(db.Eval(std::format("(SELECT body = {} FROM {})", kPacked, merged)) ==
        "1");
  CHECK(db.Eval("(SELECT body_inline FROM kept)") == "X''");
}

TEST_CASE(
    "smolqlite_service packs past a merged table whose counter was "
    "renamed") {
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp NOT NULL, ord INTEGER NOT NULL, seq INTEGER, body, "
      "UNIQUE (grp, ord))");
  db.CreateTable("kept");
  db.Merge("t", {
                    .Group = sqlextpp::Identifier{"grp"},
                    .Order = sqlextpp::Identifier{"ord"},
                    .Counter = sqlextpp::Identifier{"seq"},
                    .Tiers = {kPackAll},
                });
  db.Merge("kept", {kPackAll});
  db.Exec("ALTER TABLE t RENAME COLUMN seq TO renamed");
  db.Exec(std::format("INSERT INTO t (grp, ord, renamed, body_inline) "
                      "VALUES ('g', 1, 1, {})",
                      kPacked)
              .c_str());
  db.Exec(std::format(
              "INSERT INTO kept (grp, ord, body_inline) VALUES ('g', 1, {})",
              kPacked)
              .c_str());

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM kept)") == "X''");
  CHECK(db.Eval(std::format("(SELECT body = {} FROM t)", kPacked)) == "1");
}

TEST_CASE("smolqlite_service packs a merged table, not a copy of its schema") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(R"(
    CREATE TABLE copy (grp NOT NULL, ord INTEGER NOT NULL, body_inline,
                       body GENERATED ALWAYS AS
                         (_smolqlite_read(1, "body_inline", "grp", "ord")),
                       UNIQUE (grp, ord)))");
  for (const auto* const table : {"t", "copy"}) {
    db.Exec(std::format(
                "INSERT INTO {} (grp, ord, body_inline) VALUES ('g', 1, {})",
                table, kPacked)
                .c_str());
  }

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM t)") == "X''");
  CHECK(db.Eval(std::format("(SELECT body_inline = {} FROM copy)", kPacked)) ==
        "1");
}

TEST_CASE(
    "smolqlite_service skips strings and comments that look like a read") {
  const smolqlite::sqlutils::Db db;
  db.Exec(R"(
    CREATE TABLE t (grp NOT NULL, -- _smolqlite_read(1, note, grp, ord),
                    ord INTEGER NOT NULL /* _smolqlite_read(1, note, grp, ord) */,
                    note DEFAULT '_smolqlite_read(1, "note", "grp", "ord")',
                    body, UNIQUE (grp, ord)))");
  db.Merge("t", {kPackAll});
  db.Exec("ALTER TABLE t RENAME COLUMN body_inline TO raw");
  db.Exec(
      std::format("INSERT INTO t (grp, ord, raw) VALUES ('g', 1, {})", kPacked)
          .c_str());

  db.Service();
  CHECK(db.Eval("(SELECT raw FROM t)") == "X''");
  CHECK(db.Eval(std::format("(SELECT body = {} FROM t)", kPacked)) == "1");
  CHECK(db.Eval("(SELECT note FROM t)") ==
        R"('_smolqlite_read(1, "note", "grp", "ord")')");
}

TEST_CASE(
    "smolqlite_service packs a rebuilt table that writes its read by hand") {
  const auto [merged, inline_column, read] =
      GENERATE(table<std::string, std::string, std::string>({
          {"t", "raw", "_smolqlite_read(1, raw, grp, ord)"},
          {"t", "raw", "_SMOLQLITE_READ( 1 ,raw,grp,ord )"},
          {"t", "raw", "_smolqlite_read(/* 2, note */ 1, [raw], grp, ord)"},
          {"t2", "body_inline", "_smolqlite_read(1, +body_inline, grp, ord)"},
      }));
  CAPTURE(read);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(std::format(R"(
    CREATE TABLE rebuilt (grp NOT NULL, ord INTEGER NOT NULL, {0},
                          body GENERATED ALWAYS AS ({1}), UNIQUE (grp, ord));
    DROP TABLE t;
    ALTER TABLE rebuilt RENAME TO {2};
    CREATE INDEX _smolqlite_1_inline ON {2} (grp, ord)
     WHERE {0} COLLATE BINARY >= '' AND {0} IS NOT x'';
    INSERT INTO {2} (grp, ord, {0}) VALUES ('g', 1, {3}))",
                      inline_column, read, merged, kPacked)
              .c_str());

  db.Service();
  CHECK(db.Eval(std::format("(SELECT {} FROM {})", inline_column, merged)) ==
        "X''");
  CHECK(db.Eval(std::format("(SELECT body = {} FROM {})", kPacked, merged)) ==
        "1");
}
