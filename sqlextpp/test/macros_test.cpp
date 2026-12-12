#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "sqlextpp/functions.hpp"
#include "sqlextpp/macros.hpp"
#include "sqlextpp/sql3/client_data.hpp"
#include "sqlextpp/sql3/memory.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

namespace {

constexpr std::int64_t kAnswer = 42;
constexpr int kOutdatedVersionNumber = 3'043'002;

struct Answer {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "answer";

  auto operator()() const -> std::int64_t { return kAnswer; }
};

struct Clash {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "clash";

  auto operator()() const -> std::int64_t { return 0; }
};

struct Lifetimes {
  std::int64_t Constructed = 0;
  std::int64_t Destroyed = 0;
};

Lifetimes lifetimes;

template <sqlextpp::Function... Fs>
struct Counted {
  using Functions = sqlextpp::Functions<Fs...>;

  explicit Counted(sqlextpp::Sqlite3 /*db*/) noexcept {
    ++lifetimes.Constructed;
  }

  Counted(const Counted&) = delete;
  Counted(Counted&&) = delete;
  auto operator=(const Counted&) -> Counted& = delete;
  auto operator=(Counted&&) -> Counted& = delete;

  ~Counted() { ++lifetimes.Destroyed; }
};

using Healthy = Counted<Answer>;
using Clashing = Counted<Answer, Clash>;

class RestoreApi {
 public:
  RestoreApi() = default;
  RestoreApi(const RestoreApi&) = delete;
  RestoreApi(RestoreApi&&) = delete;
  auto operator=(const RestoreApi&) -> RestoreApi& = delete;
  auto operator=(RestoreApi&&) -> RestoreApi& = delete;

  ~RestoreApi() { sqlite3_api = saved_; }

 private:
  const sqlite3_api_routines* saved_ = sqlite3_api;
};

}  // namespace

SQLEXTPP(healthy, Healthy);
SQLEXTPP(clashing, Clashing);

TEST_CASE("an extension registers its functions and state once per database") {
  lifetimes = {};
  {
    const sqlextpp::testing::Db db;
    CHECK(sqlite3_healthy_init(db.Get(), nullptr, sqlite3_api) == SQLITE_OK);
    CHECK(sqlite3_healthy_init(db.Get(), nullptr, sqlite3_api) == SQLITE_OK);
    CHECK(db.Eval("answer()") == "42");
    CHECK(lifetimes.Constructed == 1);
  }

  CHECK(lifetimes.Destroyed == 1);
}

TEST_CASE("an extension that fails to register a function keeps no state") {
  lifetimes = {};
  const sqlextpp::testing::Db db;
  sqlextpp::Sqlite3 sqlite{db.Get()};
  sqlite.CreateFunction<Clash>();

  {
    auto query = sqlite.Prepare("SELECT 1");
    auto rows = query.Open();
    REQUIRE(rows.Step());

    char* raw = nullptr;
    CHECK(sqlite3_clashing_init(db.Get(), &raw, sqlite3_api) == SQLITE_ERROR);
    const sqlextpp::sql3::UniquePtr<char> error{raw};
    REQUIRE(error != nullptr);
    CHECK(std::string_view{error.get()} ==
          "sqlextpp error: failed to register clash: unable to delete/modify "
          "user-function due to active statements");
    CHECK_FALSE(sqlite.ClientData().Contains("clashing"));
    CHECK(lifetimes.Destroyed == 1);
  }

  CHECK(sqlite3_clashing_init(db.Get(), nullptr, sqlite3_api) == SQLITE_OK);
  CHECK(sqlite.ClientData().Contains("clashing"));
}

TEST_CASE("an extension refuses an sqlite older than 3.44.0") {
  const sqlextpp::testing::Db db;
  const RestoreApi restore;
  sqlite3_api_routines outdated = *sqlite3_api;
  outdated.libversion = [] -> const char* {
    return "3.43.2";
  };
  outdated.libversion_number = [] -> int {
    return kOutdatedVersionNumber;
  };

  char* raw = nullptr;
  CHECK(sqlite3_healthy_init(db.Get(), &raw, &outdated) == SQLITE_ERROR);
  const sqlextpp::sql3::UniquePtr<char> error{raw};

  REQUIRE(error != nullptr);
  CHECK(std::string_view{error.get()} ==
        "sqlextpp error: sqlite version too low. 3.43.2 < 3.44.0");
  CHECK_THROWS_WITH(db.Eval("answer()"), "no such function: answer");
}
