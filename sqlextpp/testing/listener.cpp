#include <catch2/catch_amalgamated.hpp>

#include "sqlextpp/testing/db.hpp"

namespace sqlextpp::testing {

namespace {

class LinkedSqlite final : public Catch::EventListenerBase {
 public:
  using Catch::EventListenerBase::EventListenerBase;

  void testRunStarting(const Catch::TestRunInfo& /*info*/) override {
    const Db db;
  }
};

}  // namespace

CATCH_REGISTER_LISTENER(LinkedSqlite)

}  // namespace sqlextpp::testing
