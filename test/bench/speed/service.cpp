#include <benchmark/benchmark.h>

#include <cstdint>
#include <stdexcept>
#include <variant>

#include "dataset.hpp"
#include "tiers/tiers.hpp"

namespace {

using smolqlite::bench::Dataset;
using smolqlite::bench::kBlobs;
using smolqlite::bench::kChat;
using smolqlite::bench::kDefaultTier;
using smolqlite::bench::kTranscripts;
using smolqlite::bench::Row;
using smolqlite::bench::Source;

constexpr std::int64_t kNewGroup = 1'000'000'000;

void ServiceIdle(benchmark::State& state, const Source& source) {
  const Dataset& dataset = Dataset::Packed(source, kDefaultTier);
  for ([[maybe_unused]] const auto iteration : state) {
    dataset.Pack();
  }
}

void ServiceNewGroup(benchmark::State& state, const Source& source) {
  const Dataset dataset{source, kDefaultTier};
  dataset.Pack();
  const auto rows = dataset.Rows(dataset.MiddleGroup());
  auto insert = dataset.Prepare(
      "INSERT INTO smolqlite (grp, ord, body_inline) VALUES (?1, ?2, ?3)");
  std::int64_t group = kNewGroup;
  for ([[maybe_unused]] const auto iteration : state) {
    state.PauseTiming();
    ++group;
    for (const Row& row : rows) {
      std::visit(
          [&](const auto& body) -> void {
            static_cast<void>(insert.Bind(group, row.Ord, body).Step());
          },
          row.Body);
    }
    state.ResumeTiming();

    dataset.Pack();
  }

  if (dataset.Unpacked() != 0) {
    throw std::logic_error{"smolqlite_service left rows unpacked"};
  }
}

}  // namespace

BENCHMARK_CAPTURE(ServiceIdle, transcripts, kTranscripts)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ServiceIdle, chat, kChat)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ServiceIdle, blobs, kBlobs)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ServiceNewGroup, transcripts, kTranscripts)
    ->Unit(benchmark::kMicrosecond);
