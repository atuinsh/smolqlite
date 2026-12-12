#include <catch2/catch_amalgamated.hpp>

#include <string>
#include <string_view>

#include "sqlutils/db.hpp"

TEST_CASE("loading registers every function with its arity") {
  const smolqlite::sqlutils::Db db;
  CHECK(db.Eval("(SELECT group_concat(name || '/' || narg, ' ' "
                "ORDER BY name, narg) FROM pragma_function_list "
                "WHERE name GLOB '*smolqlite_*')") ==
        "'_smolqlite_read/4 _smolqlite_read/5 smolqlite_column/3 "
        "smolqlite_service/1 smolqlite_version/0'");
}

TEST_CASE("loading twice on one connection keeps the functions working") {
  const smolqlite::sqlutils::Db db;
  db.LoadExtension();
  CHECK(db.Eval("typeof(smolqlite_version())") == "'text'");
}
