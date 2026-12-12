#include <catch2/catch_amalgamated.hpp>

#include <cstdint>
#include <stdexcept>
#include <utility>

#include "sqlextpp/sql3/client_data.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/testing/db.hpp"

namespace {

constexpr auto kKey = "key";

struct Tracked {
  std::int64_t* Destroyed;

  ~Tracked() { ++*Destroyed; }
};

}  // namespace

TEST_CASE("ClientData::TryEmplace keeps the first value stored under a key") {
  const sqlextpp::testing::Db db;
  auto data = sqlextpp::Sqlite3{db.Get()}.ClientData();

  CHECK(data.TryEmplace<std::int64_t>(kKey, 1).second);
  const auto [value, inserted] = data.TryEmplace<std::int64_t>(kKey, 2);

  CHECK_FALSE(inserted);
  CHECK(value == 1);
  CHECK(data.At<std::int64_t>(kKey) == 1);
}

TEST_CASE("ClientData::At throws for a key with no value") {
  const sqlextpp::testing::Db db;
  const auto data = sqlextpp::Sqlite3{db.Get()}.ClientData();
  CHECK_THROWS_AS(data.At<std::int64_t>(kKey), std::out_of_range);
}

TEST_CASE("ClientData destroys its value once, on Erase or on close") {
  const bool erase = GENERATE(true, false);
  CAPTURE(erase);
  std::int64_t destroyed = 0;
  {
    const sqlextpp::testing::Db db;
    auto data = sqlextpp::Sqlite3{db.Get()}.ClientData();
    data.TryEmplace<Tracked>(kKey, &destroyed);
    REQUIRE(data.Contains(kKey));
    if (erase) {
      data.Erase(kKey);
      CHECK_FALSE(data.Contains(kKey));
      CHECK(destroyed == 1);
    }
  }

  CHECK(destroyed == 1);
}
