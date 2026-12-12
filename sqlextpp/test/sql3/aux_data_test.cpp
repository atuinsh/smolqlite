#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>

#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/aux_data.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

namespace {

struct Calls {
  std::int64_t Count = 0;
};

template <std::size_t Argument>
struct CountOn {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};

  auto operator()(sqlextpp::Context& ctx, std::int64_t /*first*/,
                  std::int64_t /*second*/) const -> std::int64_t {
    return ++ctx.AuxData().TryEmplace<Calls, Argument>().first.Count;
  }
};

struct CountOnFirst : CountOn<0> {
  static constexpr auto kName = "count_on_first";
};

struct CountOnSecond : CountOn<1> {
  static constexpr auto kName = "count_on_second";
};

constexpr std::size_t kPastInt =
    static_cast<std::size_t>(std::numeric_limits<int>::max()) + 1;

template <std::size_t Argument>
concept Indexes =
    requires(sqlextpp::AuxData aux) { aux.TryEmplace<Calls, Argument>(); };

}  // namespace

TEST_CASE(
    "AuxData keeps its object across rows while its argument is constant") {
  const auto [expr, quoted] =
      GENERATE(table<std::string_view, std::string_view>({
          {"(SELECT group_concat(count_on_first(0, x)) FROM t)", "'1,2,3'"},
          {"(SELECT group_concat(count_on_second(0, x)) FROM t)", "'1,1,1'"},
      }));
  const sqlextpp::testing::Db db;
  sqlextpp::Sqlite3 sqlite{db.Get()};
  sqlite.CreateFunction<CountOnFirst>();
  sqlite.CreateFunction<CountOnSecond>();
  db.Exec("CREATE TABLE t (x); INSERT INTO t VALUES (1), (2), (3)");
  CHECK(db.Eval(expr) == quoted);
}

TEST_CASE(
    "AuxData::TryEmplace rejects an index sqlite would read as negative") {
  STATIC_REQUIRE(Indexes<0>);
  STATIC_REQUIRE_FALSE(Indexes<kPastInt>);
}
