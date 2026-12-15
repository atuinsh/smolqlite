#include <catch2/catch_amalgamated.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "smolqlite/fxns/column.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/identifier.hpp"

using Options = smolqlite::fxns::MergeColumn::Options;
using smolqlite::Tier;
using sqlextpp::Identifier;

template <>
struct Catch::StringMaker<Tier> {
  static auto convert(const Tier& tier) -> std::string {
    return std::format("{{idle_time_ms: {}, chunk_size_bytes: {}, level: {}}}",
                       tier.IdleTime.count(), tier.ChunkSizeBytes, tier.Level);
  }
};

template <>
struct Catch::StringMaker<Options> {
  static auto convert(const Options& options) -> std::string {
    return std::format(
        "{{group: {:?}, order: {:?}, counter: {:?}, tiers: {}, "
        "cache_size_bytes: {}}}",
        options.Group, options.Order, options.Counter,
        Catch::Detail::stringify(options.Tiers), options.CacheSizeBytes);
  }
};

namespace {

constexpr std::size_t kUniformChunkSizeBytes = 4096;

auto WithTiers(std::string_view tiers) -> std::string {
  return std::format(R"({{"group":"g","order":"o","tiers":[{}]}})", tiers);
}

auto UniformTiersJson(std::int64_t count) -> std::string {
  const auto tier = [](std::int64_t idle) -> std::string {
    return std::format(
        R"({{"idle_time_ms":{},"chunk_size_bytes":{},"level":1}})", idle,
        kUniformChunkSizeBytes);
  };
  return WithTiers(std::views::iota(std::int64_t{0}, count) |
                   std::views::transform(tier) | std::views::join_with(',') |
                   std::ranges::to<std::string>());
}

auto UniformTiers(std::int64_t count) -> std::vector<Tier> {
  const auto tier = [](std::int64_t idle) -> Tier {
    return {
        .IdleTime = std::chrono::milliseconds{idle},
        .ChunkSizeBytes = kUniformChunkSizeBytes,
        .Level = 1,
    };
  };
  return std::views::iota(std::int64_t{0}, count) |
         std::views::transform(tier) | std::ranges::to<std::vector>();
}

}  // namespace

TEST_CASE("FromJson reads options, defaulting counter, tiers and cache size") {
  const auto [json, expected] = GENERATE(table<std::string, Options>({
      {R"({"group":"g","order":"o"})",
       {.Group = Identifier{"g"}, .Order = Identifier{"o"}}},
      {R"({"group":"g","order":"o","counter":"id"})",
       {.Group = Identifier{"g"},
        .Order = Identifier{"o"},
        .Counter = Identifier{"id"}}},
      {R"({"group":"g","order":"o","cache_size_bytes":0})",
       {.Group = Identifier{"g"},
        .Order = Identifier{"o"},
        .CacheSizeBytes = 0}},
      {WithTiers(R"({"idle_time_ms":1000,"chunk_size_bytes":4096,"level":3},)"
                 R"({"idle_time_ms":2000,"chunk_size_bytes":8192,"level":9})"),
       {
           .Group = Identifier{"g"},
           .Order = Identifier{"o"},
           .Tiers =
               {
                   {
                       .IdleTime = std::chrono::milliseconds{1000},
                       .ChunkSizeBytes = 4096,
                       .Level = 3,
                   },
                   {
                       .IdleTime = std::chrono::milliseconds{2000},
                       .ChunkSizeBytes = 8192,
                       .Level = 9,
                   },
               },
       }},
      {WithTiers(R"({"idle_time_ms":0,"chunk_size_bytes":4096,"level":1})"),
       {
           .Group = Identifier{"g"},
           .Order = Identifier{"o"},
           .Tiers = {{
               .IdleTime = std::chrono::milliseconds{0},
               .ChunkSizeBytes = 4096,
               .Level = 1,
           }},
       }},
      {WithTiers(R"({"idle_time_ms":9223372036854775807,)"
                 R"("chunk_size_bytes":67108864,"level":22})"),
       {
           .Group = Identifier{"g"},
           .Order = Identifier{"o"},
           .Tiers = {{
               .IdleTime = std::chrono::milliseconds::max(),
               .ChunkSizeBytes = 67108864,
               .Level = 22,
           }},
       }},
      {UniformTiersJson(8),
       {.Group = Identifier{"g"},
        .Order = Identifier{"o"},
        .Tiers = UniformTiers(8)}},
  }));
  CAPTURE(json);
  CHECK(Options::FromJson(json) == expected);
}

TEST_CASE("FromJson rejects invalid options, naming the offending field") {
  const auto [json, message] = GENERATE(table<std::string, std::string_view>({
      {"", "invalid JSON: input is empty"},
      {R"({"group":"g","order":"o",})",
       "invalid JSON at byte 24: trailing comma is not allowed"},
      {"[]", "expected an object"},
      {"{}", R"(missing key "group")"},
      {R"({"group":"g"})", R"(missing key "order")"},
      {R"({"group":"g","order":"o","bogus":1})", R"(unknown key "bogus")"},
      {R"({"group":"g","group":"h","order":"o"})", R"(duplicate key "group")"},
      {R"({"group":"a\u0000b","order":"o"})",
       "group: invalid identifier: must not contain a NUL character"},
      {R"({"group":1,"order":"o"})", "group: expected a string"},
      {R"({"group":"g","order":"o","counter":null})",
       "counter: expected a string"},
      {R"({"group":"g","order":"o","tiers":null})", "tiers: expected an array"},
      {R"({"group":"g","order":"o","cache_size_bytes":-1})",
       "cache_size_bytes: expected a non-negative integer, got -1"},
      {WithTiers(""), "tiers: expected between 1 and 8 entries, got 0"},
      {UniformTiersJson(9), "tiers: expected between 1 and 8 entries, got 9"},
      {WithTiers("1"), "tiers[0]: expected an object"},
      {WithTiers(R"({"idle_time_ms":0,"chunk_size_bytes":4096})"),
       R"(tiers[0]: missing key "level")"},
      {WithTiers(
           R"({"idle_time_ms":0,"chunk_size_bytes":4096,"level":1,"x":1})"),
       R"(tiers[0]: unknown key "x")"},
      {WithTiers(R"({"idle_time_ms":0,"chunk_size_bytes":4095,"level":1})"),
       "tiers[0].chunk_size_bytes: expected between 4096 and 67108864, got "
       "4095"},
      {WithTiers(R"({"idle_time_ms":0,"chunk_size_bytes":67108865,"level":1})"),
       "tiers[0].chunk_size_bytes: expected between 4096 and 67108864, got "
       "67108865"},
      {WithTiers(R"({"idle_time_ms":0,"chunk_size_bytes":4096,"level":0})"),
       "tiers[0].level: expected between 1 and 22, got 0"},
      {WithTiers(R"({"idle_time_ms":0,"chunk_size_bytes":4096,"level":23})"),
       "tiers[0].level: expected between 1 and 22, got 23"},
      {WithTiers(R"({"idle_time_ms":-1,"chunk_size_bytes":4096,"level":1})"),
       "tiers[0].idle_time_ms: expected a non-negative integer, got -1"},
      {WithTiers(R"({"idle_time_ms":1.5,"chunk_size_bytes":4096,"level":1})"),
       "tiers[0].idle_time_ms: expected an integer"},
      {WithTiers(R"({"idle_time_ms":9223372036854775808,)"
                 R"("chunk_size_bytes":4096,"level":1})"),
       "tiers[0].idle_time_ms: expected between 0 and 9223372036854775807, "
       "got 9223372036854775808"},
      {WithTiers(R"({"idle_time_ms":18446744073709551616,)"
                 R"("chunk_size_bytes":4096,"level":1})"),
       "tiers[0].idle_time_ms: expected a 64-bit integer, got "
       "18446744073709551616"},
      {WithTiers(R"({"idle_time_ms":5,"chunk_size_bytes":4096,"level":1},)"
                 R"({"idle_time_ms":5,"chunk_size_bytes":4096,"level":1})"),
       "tiers[1].idle_time_ms: expected more than tiers[0].idle_time_ms (5), "
       "got 5"},
      {WithTiers(R"({"idle_time_ms":5,"chunk_size_bytes":8192,"level":1},)"
                 R"({"idle_time_ms":6,"chunk_size_bytes":4096,"level":1})"),
       "tiers[1].chunk_size_bytes: expected at least "
       "tiers[0].chunk_size_bytes (8192), got 4096"},
  }));
  CAPTURE(json);
  REQUIRE_THROWS_MATCHES(
      Options::FromJson(json), sqlextpp::exception::InvalidFunctionArgument,
      Catch::Matchers::Message(std::format(
          "invalid value for smolqlite_column(options_json): {}", message)));
}

TEST_CASE("FromJson reads back every option ToJson writes") {
  const Options options = {
      .Group = Identifier{"g"},
      .Order = Identifier{"o"},
      .Counter = Identifier{"id"},
      .Tiers = UniformTiers(2),
      .CacheSizeBytes = 0,
  };
  CHECK(Options::FromJson(options.ToJson()) == options);
}
