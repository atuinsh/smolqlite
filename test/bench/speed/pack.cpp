#include <benchmark/benchmark.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "dataset.hpp"
#include "sqlutils/db.hpp"
#include "tiers/tiers.hpp"

namespace {

using smolqlite::bench::Dataset;
using smolqlite::bench::kBlobs;
using smolqlite::bench::kChat;
using smolqlite::bench::kTranscripts;
using smolqlite::bench::Source;
using smolqlite::bench::Tier;
using smolqlite::sqlutils::Db;

void PackAll(benchmark::State& state, const Source& source,
             const Db::Tier& tier) {
  std::optional<Dataset> dataset{std::in_place, source, tier};
  bool packed = false;
  for ([[maybe_unused]] const auto iteration : state) {
    if (packed) {
      state.PauseTiming();
      dataset.emplace(source, tier);
      state.ResumeTiming();
    }

    dataset->Pack();
    packed = true;
  }

  if (dataset->PackAgain() != 0) {
    throw std::logic_error{"smolqlite_service left rows a second pass packed"};
  }
}

}  // namespace

BENCHMARK_CAPTURE(PackAll, transcripts_16KiB_zstd3, kTranscripts, Tier(16, 3))
    ->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(PackAll, transcripts_64KiB_zstd3, kTranscripts, Tier(64, 3))
    ->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(PackAll, transcripts_256KiB_zstd3, kTranscripts, Tier(256, 3))
    ->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(PackAll, chat_256KiB_zstd3, kChat, Tier(256, 3))
    ->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(PackAll, blobs_256KiB_zstd3, kBlobs, Tier(256, 3))
    ->Unit(benchmark::kMillisecond);
