#include <catch2/catch_amalgamated.hpp>

#include "e2e/extension.hpp"
#include "sqlextpp/testing/db.hpp"

TEST_CASE("loading registers every function with its arity") {
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  CHECK(db.Eval("(SELECT group_concat(name || '/' || narg, ' ' ORDER BY name)"
                " FROM pragma_function_list WHERE name GLOB '*smolqlite_*')") ==
        "'_smolqlite_read/4 smolqlite_column/3 smolqlite_service/1 "
        "smolqlite_version/0'");
}

TEST_CASE("loading twice on one connection keeps the functions working") {
  const sqlextpp::testing::Db db;
  smolqlite::e2e::LoadExtension(db);
  smolqlite::e2e::LoadExtension(db);
  CHECK(db.Eval("typeof(smolqlite_version())") == "'text'");
}
