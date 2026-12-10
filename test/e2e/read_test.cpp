#include <catch2/catch_amalgamated.hpp>

#include <format>
#include <string_view>

#include "e2e/extension.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("_smolqlite_read returns the inline value when there is one") {
  const auto quoted = GENERATE(as<std::string_view>{}, "'inline'", "''");
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  CHECK(db.Eval(std::format("_smolqlite_read(1, {}, 'g', 1)", quoted)) ==
        quoted);
}
