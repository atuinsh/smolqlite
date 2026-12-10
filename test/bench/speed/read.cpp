#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>

#include "codspeed/benchmark.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "transcripts.hpp"

namespace {

using smolqlite::bench::Table;
using smolqlite::bench::Transcripts;

constexpr std::int64_t kTranscript = 25;
constexpr std::int64_t kMessage = 40;

auto Bytes(sqlextpp::Query& query) -> std::size_t {
  std::size_t bytes = 0;
  for (const auto& row : query.Rows()) {
    bytes += row.Text(0).value_or("").size();
  }
  return bytes;
}

}  // namespace

TEST_CASE("read a transcript") {
  const Transcripts transcripts;
  transcripts.Pack();
  REQUIRE(transcripts.Unpacked() == 0);
  REQUIRE(transcripts.Mismatches() == std::nullopt);

  for (const Table& table : Transcripts::kTables) {
    auto query = transcripts.Prepare(std::format(
        "SELECT body FROM {} WHERE grp = ?1 ORDER BY ord", table.Name));
    CODSPEED_BENCHMARK(table.Name)->std::size_t {
      return Bytes(query.Bind(kTranscript));
    };
  }
}

TEST_CASE("read a message") {
  const Transcripts transcripts;
  transcripts.Pack();
  REQUIRE(transcripts.Unpacked() == 0);
  REQUIRE(transcripts.Mismatches() == std::nullopt);

  for (const Table& table : Transcripts::kTables) {
    auto query = transcripts.Prepare(std::format(
        "SELECT body FROM {} WHERE grp = ?1 AND ord = ?2", table.Name));
    CODSPEED_BENCHMARK(table.Name)->std::size_t {
      return Bytes(query.Bind(kTranscript, kMessage));
    };
  }
}
