#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstddef>
#include <format>
#include <optional>
#include <string_view>

#include "smolqlite/fxns/column.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlutils/db.hpp"

namespace {

using Options = smolqlite::fxns::MergeColumn::Options;

}  // namespace

TEST_CASE("_smolqlite_read returns the inline value when there is one") {
  const auto quoted = GENERATE(as<std::string_view>{}, "'inline'", "''");
  const smolqlite::sqlutils::Db db;
  CHECK(db.Eval(std::format("_smolqlite_read(1, {}, 'g', 1)", quoted)) ==
        quoted);
}

TEST_CASE("a statement alternating between groups reads each row's own chunk") {
  const std::size_t cache_size_bytes =
      GENERATE(0UZ, Options::kDefaultCacheSizeBytes);
  CAPTURE(cache_size_bytes);
  const smolqlite::sqlutils::Db db;
  for (const std::string_view table : {"merged", "plain"}) {
    db.CreateTable(table);
    db.Exec(std::format(R"(
      WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 100)
      INSERT INTO {} (grp, ord, body)
      SELECT grp, i, format('message %d of group %s', i, grp)
        FROM n, (SELECT 'a' AS grp UNION ALL SELECT 'b')
       ORDER BY i, grp)",
                        table)
                .c_str());
  }

  db.Merge("merged",
           Options{
               .Group = sqlextpp::Identifier{"grp"},
               .Order = sqlextpp::Identifier{"ord"},
               .Tiers =
                   {
                       {
                           .IdleTime = std::chrono::milliseconds{0},
                           .ChunkSizeBytes = Options::Tier::kMinSizeBytes,
                           .Level = 1,
                       },
                   },
               .CacheSizeBytes = cache_size_bytes,
           });
  db.Service();

  REQUIRE(db.Int("SELECT count(*) FROM merged WHERE body_inline IS x''") ==
          200);
  REQUIRE(db.Int("SELECT count(DISTINCT first_ord) < count(*) "
                 "FROM _smolqlite_1_chunks") == 1);
  CHECK(db.Mismatches("plain", "merged") == std::nullopt);
}
