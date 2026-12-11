#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <ranges>
#include <stdexcept>
#include <string>

#include "smolqlite/lru_cache.hpp"

namespace {

struct Item {
  std::int64_t Key;
  std::size_t Bytes;

  [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t { return Bytes; }
};

struct Access {
  std::int64_t Key;
  std::size_t Bytes;
};

struct WeighedKey {
  std::int64_t Id;
  std::size_t Bytes;

  struct Hash {
    [[nodiscard]] auto operator()(const WeighedKey& key) const noexcept
        -> std::size_t {
      return std::hash<std::int64_t>{}(key.Id);
    }
  };

  [[nodiscard]] auto operator==(const WeighedKey& other) const
      -> bool = default;

  [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t { return Bytes; }
};

using Cache = smolqlite::LruCache<std::int64_t, Item>;

constexpr std::size_t kBudgetBytes = 8;

auto Outcomes(Cache& cache, std::initializer_list<Access> accesses)
    -> std::string {
  return accesses |
         std::views::transform([&cache](const Access& access) -> char {
           bool made = false;
           const Item& item = cache.GetOrInsert(access.Key, [&] -> Item {
             made = true;
             return {.Key = access.Key, .Bytes = access.Bytes};
           });
           if (item.Key != access.Key) {
             return '?';
           }

           return made ? 'M' : 'H';
         }) |
         std::ranges::to<std::string>();
}

auto Outcomes(std::initializer_list<Access> accesses) -> std::string {
  Cache cache{kBudgetBytes};
  return Outcomes(cache, accesses);
}

}  // namespace

TEST_CASE("LruCache evicts the least recently used entry past its budget") {
  CHECK(Outcomes({{1, 4}, {2, 4}, {1, 4}, {3, 4}, {1, 4}, {2, 4}}) == "MMHMHM");
}

TEST_CASE("LruCache keeps an entry over its budget until the next miss") {
  CHECK(Outcomes({{1, 4}, {2, 16}, {2, 16}, {1, 4}, {2, 16}}) == "MMHMM");
}

TEST_CASE("LruCache caches nothing when making the value throws") {
  Cache cache{kBudgetBytes};
  CHECK_THROWS_AS(
      cache.GetOrInsert(1, [] -> Item { throw std::runtime_error{"corrupt"}; }),
      std::runtime_error);

  bool made = false;
  const Item& item = cache.GetOrInsert(1, [&] -> Item {
    made = true;
    return {.Key = 1, .Bytes = 4};
  });
  CHECK(made);
  CHECK(item.Key == 1);
}

TEST_CASE("LruCache forgets every entry and its bytes on Clear") {
  Cache cache{kBudgetBytes};
  REQUIRE(Outcomes(cache, {{1, 4}, {2, 4}}) == "MM");
  cache.Clear();
  CHECK(Outcomes(cache, {{1, 4}, {3, 4}, {1, 4}}) == "MMH");
}

TEST_CASE("LruCache counts the keys it holds toward its budget") {
  smolqlite::LruCache<WeighedKey, Item, WeighedKey::Hash> cache{kBudgetBytes};
  const auto outcome = [&cache](const WeighedKey& key) -> char {
    bool made = false;
    static_cast<void>(cache.GetOrInsert(key, [&made] -> Item {
      made = true;
      return {.Key = 0, .Bytes = 0};
    }));
    return made ? 'M' : 'H';
  };

  const WeighedKey first{.Id = 1, .Bytes = kBudgetBytes};
  const WeighedKey second{.Id = 2, .Bytes = kBudgetBytes};
  CHECK(std::string{outcome(first), outcome(second), outcome(first)} == "MMM");
}
