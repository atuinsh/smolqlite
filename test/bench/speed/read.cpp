#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <format>

#include "sqlextpp/sql3/query.hpp"
#include "transcripts.hpp"

namespace {

using smolqlite::bench::kPlain;
using smolqlite::bench::kSmolqlite;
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

void ReadTranscript(benchmark::State& state, const Table& table) {
  auto query = Transcripts::Packed().Prepare(std::format(
      "SELECT body FROM {} WHERE grp = ?1 ORDER BY ord", table.Name));
  for ([[maybe_unused]] const auto iteration : state) {
    benchmark::DoNotOptimize(Bytes(query.Bind(kTranscript)));
  }
}

void ReadMessage(benchmark::State& state, const Table& table) {
  auto query = Transcripts::Packed().Prepare(std::format(
      "SELECT body FROM {} WHERE grp = ?1 AND ord = ?2", table.Name));
  for ([[maybe_unused]] const auto iteration : state) {
    benchmark::DoNotOptimize(Bytes(query.Bind(kTranscript, kMessage)));
  }
}

}  // namespace

BENCHMARK_CAPTURE(ReadTranscript, plain, kPlain)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadTranscript, smolqlite, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadMessage, plain, kPlain)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadMessage, smolqlite, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
