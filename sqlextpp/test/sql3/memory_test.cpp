#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>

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

TEST_CASE("Allocator allocates nothing for zero elements") {
  CHECK(sqlextpp::sql3::Allocator<std::int64_t>{}.allocate(0) == nullptr);
}

TEST_CASE(
    "Allocator throws bad_array_new_length when the byte count overflows") {
  CHECK_THROWS_AS(sqlextpp::sql3::Allocator<std::int64_t>{}.allocate(
                      std::numeric_limits<std::size_t>::max()),
                  std::bad_array_new_length);
}
