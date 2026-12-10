#include <catch2/catch_amalgamated.hpp>

#include "sqlextpp/sql3/memory.hpp"

namespace {

struct ThrowsOnDestroy {
  // NOLINTNEXTLINE(bugprone-unsafe-to-allow-exceptions)
  ~ThrowsOnDestroy() noexcept(false) = default;
};

struct alignas(2 * sqlextpp::sql3::kMallocAlignment) Overaligned {};

}  // namespace

TEMPLATE_TEST_CASE("Ownable rejects a type sqlite cannot hold and destroy", "",
                   ThrowsOnDestroy, Overaligned) {
  STATIC_REQUIRE_FALSE(sqlextpp::sql3::Ownable<TestType>);
}
