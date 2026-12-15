#include <catch2/catch_amalgamated.hpp>

#include <array>
#include <chrono>
#include <ratio>
#include <span>
#include <vector>

#include "smolqlite/pack/column_packer.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("a column becomes idle at the same cutoff across clock precisions") {
  const sqlextpp::testing::Db db;
  const sqlextpp::Sqlite3 sqlite{db.Get()};
  constexpr smolqlite::ConfigId kId{1};
  static_cast<void>(smolqlite::tables::Checkpoints::Create(sqlite, kId));
  db.Exec(
      "INSERT INTO _smolqlite_1_checkpoints(time_ms, counter) VALUES (0, 1)");

  constexpr std::array kTiers{
      smolqlite::Tier{std::chrono::seconds{1}, 4096, 1},
      smolqlite::Tier{std::chrono::seconds{2}, 8192, 9},
  };
  const smolqlite::pack::ColumnPacker packer{sqlite, kId, kTiers,
                                             sqlite.Encoding()};
  constexpr auto kCutoff = std::chrono::sys_time{std::chrono::seconds{1}};
  CHECK(packer.ScheduleAt(kCutoff - std::chrono::microseconds{1})
            .Cutoffs.empty());
  const auto settled = packer.ScheduleAt(kCutoff);
  REQUIRE(settled.Cutoffs.size() == 1);

  // No writes or changes to tier zero between these service calls.
  constexpr auto kNext = kCutoff + std::chrono::seconds{1};
  CHECK(packer.ScheduleAt(kNext - std::chrono::milliseconds{1}) == settled);
  const auto due = packer.ScheduleAt(kNext);
  REQUIRE(due.Cutoffs.size() == 2);
  CHECK(due.Cutoffs.front() == settled.Cutoffs.front());
  CHECK(due != settled);
}
