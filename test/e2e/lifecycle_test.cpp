#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"

namespace {

constexpr smolqlite::sqlutils::Db::Tier kTier = {std::chrono::days{1}, 4096, 3};

constexpr smolqlite::sqlutils::Db::Tier kPackAll = {
    std::chrono::milliseconds{0}, 4096, 1};

constexpr std::string_view kDumpTablesSql = R"(
SELECT name, sql FROM sqlite_schema
 WHERE type = 'table' AND name <> 'sqlite_sequence'
 ORDER BY rowid)";

constexpr std::string_view kDumpColumnsSql = R"(
SELECT group_concat(format('quote("%w")', name), ', ')
  FROM pragma_table_xinfo(?1) WHERE hidden = 0)";

constexpr std::string_view kDumpRowsSql =
    "SELECT format('INSERT INTO %s VALUES(%s);', ?1, concat_ws(',', {1})) "
    "FROM {0}";

constexpr std::string_view kDumpSchemaSql = R"(
SELECT sql FROM sqlite_schema
 WHERE type IN ('index', 'trigger') AND sql IS NOT NULL
 ORDER BY type DESC)";

[[nodiscard]] auto Dump(const smolqlite::sqlutils::Db& db) -> std::string {
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  std::string script = "BEGIN;\n";
  auto tables = sqlite.Prepare(kDumpTablesSql);
  for (const auto& table : tables.Open()) {
    const std::string name{table.Text(0).value_or("")};
    const std::string quoted = sqlextpp::Identifier{name}.Quoted();
    script += std::format("{};\n", table.Text(1).value_or(""));

    auto columns = sqlite.Prepare(kDumpColumnsSql);
    auto found = columns.Open(name);
    static_cast<void>(found.Step());
    auto rows = sqlite.Prepare(
        std::format(kDumpRowsSql, quoted, found.Text(0).value_or("")));
    for (const auto& row : rows.Open(quoted)) {
      script += std::format("{}\n", row.Text(0).value_or(""));
    }
  }

  auto schema = sqlite.Prepare(kDumpSchemaSql);
  for (const auto& object : schema.Open()) {
    script += std::format("{};\n", object.Text(0).value_or(""));
  }

  return script + "COMMIT;\n";
}

constexpr std::string_view kObjects = R"((
  SELECT group_concat(type || ' ' || name, ', ' ORDER BY name)
    FROM sqlite_schema WHERE tbl_name = 't' AND name GLOB '_smolqlite_*'))";

constexpr std::string_view kPacked = "printf('%.64c', 'p')";

void Rebuild(const smolqlite::sqlutils::Db& db, std::string_view definition,
             std::string_view copy) {
  db.Exec(std::format(R"(
    BEGIN;
    CREATE TABLE t_new ({});
    INSERT INTO t_new {};
    DROP TABLE t;
    ALTER TABLE t_new RENAME TO t;
    COMMIT)",
                      definition, copy)
              .c_str());
}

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
      "UPDATE {0} SET {1} = printf('%.64c', 'e') WHERE grp = 'idle' AND ord = "
      "7");
  messages.Write("DELETE FROM {0} WHERE grp = 'idle' AND ord = 8");
  messages.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('idle', 205, printf('%.64c', "
      "'r'))");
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
  messages.Write(
      "INSERT INTO {0} (grp, ord, {1}) VALUES ('g', 1, printf('%.64c', 'a')), "
      "('g', 3, printf('%.64c', 'c'))");
  messages.Service();
  messages.PassOneDay();
  messages.Service();
  messages.Write("INSERT INTO {0} (grp, ord, {1}) VALUES ('g', 2, x'')");
  messages.Write("UPDATE {0} SET {1} = 'first' WHERE ord = 2");
  messages.Write("UPDATE {0} SET {1} = x'' WHERE ord = 2");
  REQUIRE(messages.Eval("(SELECT group_concat(ord) FROM _smolqlite_1_dead)") ==
          "'2'");
  messages.Write(std::format(
      "UPDATE OR {} {{0}} SET {{1}} = 'second' WHERE ord = 2", mode));
  CHECK(messages.Mismatches() == std::nullopt);
}

TEST_CASE("smolqlite_service packs past a merged table that was dropped") {
  const bool recreated = GENERATE(false, true);
  CAPTURE(recreated);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("dropped");
  db.CreateTable("kept");
  db.Exec(
      "INSERT INTO kept (grp, ord, body) VALUES ('g', 1, printf('%.64c', "
      "'p'))");
  db.Merge("dropped", {kPackAll});
  db.Merge("kept", {kPackAll});
  db.Exec("DROP TABLE dropped");
  if (recreated) {
    db.CreateTable("dropped");
    db.Exec("INSERT INTO dropped (grp, ord, body) VALUES ('g', 1, 'plain')");
  }

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM kept)") == "X''");
  CHECK(db.Eval("(SELECT body = printf('%.64c', 'p') FROM kept)") == "1");
  if (recreated) {
    CHECK(db.Eval("(SELECT body FROM dropped)") == "'plain'");
  }
}

TEST_CASE("promotion preserves text across a change of database encoding") {
  const std::string encoding = GENERATE("UTF-16le", "UTF-16be");
  CAPTURE(encoding);
  const smolqlite::sqlutils::Db original;
  original.Exec(std::format("PRAGMA encoding = '{}'", encoding).c_str());
  original.CreateTable("merged");
  original.CreateTable("plain");
  original.Exec(
      "INSERT INTO plain VALUES ('g', 1, replace(printf('%.64c', 'x'), 'x', "
      "'café')), ('g', 2, x'00ff');"
      "INSERT INTO merged SELECT * FROM plain");
  original.Merge("merged", {kPackAll, kTier});
  original.Service();

  const smolqlite::sqlutils::Db restored;
  restored.Exec(Dump(original).c_str());
  REQUIRE(restored.Mismatches("plain", "merged") == std::nullopt);
  restored.Exec(
      "INSERT INTO plain VALUES ('g', 3, replace(printf('%.64c', 'x'), 'x', "
      "'日本語'));"
      "INSERT INTO merged (grp, ord, body_inline) SELECT * FROM plain WHERE "
      "ord = 3");
  restored.Service();
  restored.Exec(
      "UPDATE _smolqlite_1_checkpoints SET time_ms = 1;"
      "UPDATE _smolqlite_1_chunks SET idle_since_ms = 1");
  restored.Service();
  CHECK(restored.Int(
            "SELECT count(*) FROM _smolqlite_1_chunks WHERE tier = 1") == 2);
  CHECK(restored.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE("restoring a dump keeps every row of a merged table") {
  const bool config_first = GENERATE(false, true);
  CAPTURE(config_first);
  const smolqlite::sqlutils::Db db;
  if (config_first) {
    db.CreateTable("first");
    db.Merge("first", {kPackAll});
  }

  for (const std::string_view table : {"plain", "merged"}) {
    db.CreateTable(table);
    db.Exec(std::format(R"(
      WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 100)
      INSERT INTO {} (grp, ord, body)
      SELECT 'g' || (i % 3), i, printf('%d %.64c', i, 'x') FROM n)",
                        table)
                .c_str());
  }

  db.Merge("merged", {kPackAll});
  db.Service();
  REQUIRE(db.Int("SELECT count(*) FROM merged WHERE body_inline IS NOT x''") ==
          0);

  const smolqlite::sqlutils::Db restored;
  REQUIRE_NOTHROW(restored.Exec(Dump(db).c_str()));
  CHECK(restored.Mismatches("plain", "merged") == std::nullopt);
}

TEST_CASE(
    "smolqlite_service restores the index and triggers of a rebuilt merged "
    "table") {
  const std::string recreated = GENERATE(
      "",
      "CREATE INDEX _smolqlite_1_inline ON t (grp, ord) "
      "WHERE body_inline COLLATE BINARY >= '' AND body_inline IS NOT x''");
  const auto [write, error] = GENERATE(table<std::string, std::string>({
      {"UPDATE t SET ord = 5 WHERE ord = 2",
       "smolqlite: cannot change the group or order of a merged row"},
      {"UPDATE t SET body_inline = body_inline WHERE ord = 2",
       "smolqlite: cannot write x'' over a packed value"},
      {"INSERT INTO t (grp, ord, body_inline) VALUES ('g', 'x', 'loose')",
       "smolqlite: order values must be integers"},
  }));
  CAPTURE(recreated, write);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.CreateTable("other");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, printf('%.64c', 'a')), "
      "('g', 2, printf('%.64c', 'b'))");
  db.Merge("t", {kPackAll});
  db.Merge("other", {kPackAll});
  db.Service();
  const std::string objects = db.Eval(kObjects);
  Rebuild(db,
          "grp NOT NULL, ord INTEGER NOT NULL, extra, body_inline, body "
          "GENERATED ALWAYS AS (_smolqlite_read(1, body_inline, grp, ord)) "
          "VIRTUAL, UNIQUE (grp, ord)",
          "(grp, ord, body_inline) SELECT grp, ord, body_inline FROM t");
  if (!recreated.empty()) {
    db.Exec(recreated.c_str());
  }

  db.Exec(
      "INSERT INTO t (grp, ord, body_inline) "
      "VALUES ('g', 3, printf('%.64c', 'c'))");
  db.Exec(
      "INSERT INTO other (grp, ord, body_inline) "
      "VALUES ('g', 1, printf('%.64c', 'd'))");

  db.Service();
  CHECK(db.Eval(kObjects) == objects);
  CHECK(db.Eval("(SELECT count(*) FROM t WHERE body_inline IS NOT x'')") ==
        "0");
  CHECK(db.Eval("(SELECT body_inline FROM other)") == "X''");
  CHECK_THROWS_WITH(db.Exec(write.c_str()), error);
  CHECK(db.Eval("(SELECT group_concat(ord || substr(body, 1, 1)) FROM t)") ==
        "'1a,2b,3c'");
}

TEST_CASE("smolqlite_service skips a rebuilt merged table missing a column") {
  const auto [definition, copy] = GENERATE(table<std::string, std::string>({
      {"grp NOT NULL, ord INTEGER NOT NULL, body_inline, UNIQUE (grp, ord)",
       "(grp, ord, body_inline) SELECT grp, ord, body_inline FROM t"},
      {"session NOT NULL, ord INTEGER NOT NULL, body_inline, body GENERATED "
       "ALWAYS AS (_smolqlite_read(1, body_inline, session, ord)) VIRTUAL, "
       "UNIQUE (session, ord)",
       "(session, ord, body_inline) SELECT grp, ord, body_inline FROM t"},
  }));
  CAPTURE(definition);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.CreateTable("other");
  db.Exec(
      "INSERT INTO t (grp, ord, body) VALUES ('g', 1, printf('%.64c', 'a'))");
  db.Merge("t", {kPackAll});
  db.Merge("other", {kPackAll});
  db.Service();
  Rebuild(db, definition, copy);
  db.Exec("INSERT INTO t VALUES ('g', 2, printf('%.64c', 'b'))");
  db.Exec(
      "INSERT INTO other (grp, ord, body_inline) "
      "VALUES ('g', 1, printf('%.64c', 'c'))");

  db.Service();
  CHECK(db.Eval(kObjects) == "NULL");
  CHECK(db.Eval("(SELECT count(*) FROM t WHERE body_inline IS NOT x'')") ==
        "1");
  CHECK(db.Eval("(SELECT body_inline FROM other)") == "X''");
}

TEST_CASE("smolqlite_service packs a merged table after a rename") {
  const std::string counter = GENERATE("rowid", "ord");
  const auto [rename, merged, columns, inline_column, body] = GENERATE(
      table<std::string, std::string, std::string, std::string, std::string>({
          {R"(ALTER TABLE t RENAME TO "t 2")", R"("t 2")",
           "grp, ord, body_inline", "body_inline", "body"},
          {"ALTER TABLE t RENAME COLUMN body_inline TO raw", "t",
           "grp, ord, raw", "raw", "body"},
          {"ALTER TABLE t RENAME COLUMN body TO content", "t",
           "grp, ord, body_inline", "body_inline", "content"},
          {R"(ALTER TABLE t RENAME COLUMN grp TO "g""x")", "t",
           R"("g""x", ord, body_inline)", "body_inline", "body"},
          {"ALTER TABLE t RENAME COLUMN ord TO [o r]", "t",
           R"(grp, "o r", body_inline)", "body_inline", "body"},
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
  CHECK(db.Eval(std::format("(SELECT {} = {} FROM {})", body, kPacked,
                            merged)) == "1");
  CHECK(db.Eval("(SELECT body_inline FROM kept)") == "X''");
}

TEST_CASE("smolqlite_service packs a merged table whose counter was renamed") {
  const smolqlite::sqlutils::Db db;
  db.Exec(
      "CREATE TABLE t (grp NOT NULL, ord INTEGER NOT NULL, seq INTEGER, body, "
      "UNIQUE (grp, ord))");
  db.Merge("t", {
                    .Group = sqlextpp::Identifier{"grp"},
                    .Order = sqlextpp::Identifier{"ord"},
                    .Counter = sqlextpp::Identifier{"seq"},
                    .Tiers = {kPackAll},
                });
  db.Exec("ALTER TABLE t RENAME COLUMN seq TO renamed");
  db.Exec(std::format("INSERT INTO t (grp, ord, renamed, body_inline) "
                      "VALUES ('g', 1, 1, {})",
                      kPacked)
              .c_str());

  db.Service();
  CHECK(db.Eval("(SELECT body_inline FROM t)") == "X''");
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
    "smolqlite_service packs a renamed table, not what took its old name") {
  const auto [reuse, merged, inline_column, other] =
      GENERATE(table<std::string, std::string, std::string, std::string>({
          {"ALTER TABLE t RENAME TO t2; CREATE TABLE t (grp, ord, body_inline)",
           "t2", "body_inline", "t"},
          {"ALTER TABLE t RENAME COLUMN body_inline TO raw; "
           "ALTER TABLE t ADD COLUMN body_inline",
           "t", "raw", "t"},
      }));
  CAPTURE(reuse);
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec(reuse.c_str());
  db.Exec(std::format("INSERT INTO {} (grp, ord, {}) VALUES ('g', 1, {})",
                      merged, inline_column, kPacked)
              .c_str());
  db.Exec(
      std::format("INSERT INTO {} (grp, ord, body_inline) VALUES ('h', 1, {})",
                  other, kPacked)
          .c_str());

  db.Service();
  CHECK(db.Eval(std::format("(SELECT {} FROM {} WHERE grp = 'g')",
                            inline_column, merged)) == "X''");
  CHECK(db.Eval(std::format("(SELECT body = {} FROM {} WHERE grp = 'g')",
                            kPacked, merged)) == "1");
  CHECK(db.Eval(std::format("(SELECT body_inline = {} FROM {} WHERE grp = 'h')",
                            kPacked, other)) == "1");
}

TEST_CASE("smolqlite_service restores a renamed table after a rebuild") {
  const smolqlite::sqlutils::Db db;
  db.CreateTable("t");
  db.Merge("t", {kPackAll});
  db.Exec("ALTER TABLE t RENAME COLUMN grp TO session");
  db.Service();
  const std::string objects = db.Eval(kObjects);
  Rebuild(
      db,
      "session NOT NULL, ord INTEGER NOT NULL, body_inline, body GENERATED "
      "ALWAYS AS (_smolqlite_read(1, body_inline, session, ord)) VIRTUAL, "
      "UNIQUE (session, ord)",
      "(session, ord, body_inline) SELECT session, ord, body_inline FROM t");
  db.Exec(std::format(
              "INSERT INTO t (session, ord, body_inline) VALUES ('g', 1, {})",
              kPacked)
              .c_str());

  db.Service();
  CHECK(db.Eval(kObjects) == objects);
  CHECK(db.Eval("(SELECT body_inline FROM t)") == "X''");
  CHECK(db.Eval(std::format("(SELECT body = {} FROM t)", kPacked)) == "1");
}

TEST_CASE("smolqlite_service packs merged tables that swapped names") {
  const smolqlite::sqlutils::Db db;
  for (const auto* const table : {"t", "u"}) {
    db.CreateTable(table);
    db.Merge(table, {kPackAll});
  }
  db.Exec(
      "ALTER TABLE t RENAME TO swap; ALTER TABLE u RENAME TO t; "
      "ALTER TABLE swap RENAME TO u");
  for (const auto* const table : {"t", "u"}) {
    db.Exec(std::format("INSERT INTO {0} (grp, ord, body_inline) "
                        "VALUES ('g', 1, printf('%.64c', '{0}'))",
                        table)
                .c_str());
  }

  db.Service();
  CHECK(db.Eval("(SELECT group_concat(id || ' ' || tbl, ', ' ORDER BY id) "
                "FROM _smolqlite_config)") == "'1 u, 2 t'");
  for (const auto* const table : {"t", "u"}) {
    CAPTURE(table);
    CHECK(db.Eval(std::format("(SELECT body_inline FROM {})", table)) == "X''");
    CHECK(db.Eval(std::format("(SELECT substr(body, 1, 1) FROM {})", table)) ==
          std::format("'{}'", table));
  }
}
