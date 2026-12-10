#include <catch2/catch_amalgamated.hpp>

#include <cstdint>
#include <format>

#include "codspeed/benchmark.hpp"
#include "transcripts.hpp"

namespace {

using smolqlite::bench::Message;
using smolqlite::bench::Table;
using smolqlite::bench::Transcripts;

constexpr std::int64_t kTranscript = 25;
constexpr std::int64_t kFirstNewGroup = 1'000'000;

}  // namespace

TEST_CASE("write a transcript") {
  const Transcripts transcripts;
  const auto messages = transcripts.Messages(kTranscript);
  REQUIRE(!messages.empty());

  for (const Table& table : Transcripts::kTables) {
    auto insert = transcripts.Prepare(
        std::format("INSERT INTO {} (grp, ord, {}) VALUES (?1, ?2, ?3)",
                    table.Name, table.Writable));
    std::int64_t group = kFirstNewGroup;
    CODSPEED_BENCHMARK(table.Name)->void {
      ++group;
      for (const Message& message : messages) {
        static_cast<void>(insert.Bind(group, message.Ord, message.Body).Step());
      }
    };
  }
}
