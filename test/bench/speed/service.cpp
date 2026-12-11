#include <benchmark/benchmark.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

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

auto WithNewGroup(const Source& source) -> std::unique_ptr<const Dataset> {
  auto dataset = std::make_unique<const Dataset>(source, kDefaultTier);
  dataset->Pack();
  auto insert = dataset->Prepare(
      "INSERT INTO smolqlite (grp, ord, body_inline) VALUES (?1, ?2, ?3)");
  for (const Row& row : dataset->Rows(dataset->MiddleGroup())) {
    std::visit(
        [&](const auto& body) -> void {
          insert.Open(kNewGroup, row.Ord, body).Exec();
        },
        row.Body);
  }
  return dataset;
}

void ServiceNewGroup(benchmark::State& state, const Source& source) {
  auto dataset = WithNewGroup(source);
  bool serviced = false;
  for ([[maybe_unused]] const auto iteration : state) {
    if (serviced) {
      state.PauseTiming();
      dataset = WithNewGroup(source);
      state.ResumeTiming();
    }

    dataset->Pack();
    serviced = true;
  }

  if (dataset->PackAgain() != 0) {
    throw std::logic_error{"smolqlite_service left rows a second pass packed"};
  }
}

}  // namespace

BENCHMARK_CAPTURE(ServiceIdle, transcripts, kTranscripts)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ServiceIdle, chat, kChat)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ServiceIdle, blobs, kBlobs)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ServiceNewGroup, transcripts, kTranscripts)
    ->Unit(benchmark::kMicrosecond);
