#include <catch2/catch_amalgamated.hpp>

#include <format>
#include <string_view>

#include "sqlutils/db.hpp"

TEST_CASE("_smolqlite_read returns the inline value when there is one") {
  const auto quoted = GENERATE(as<std::string_view>{}, "'inline'", "''");
  const smolqlite::sqlutils::Db db;
  CHECK(db.Eval(std::format("_smolqlite_read(1, {}, 'g', 1)", quoted)) ==
        quoted);
}
