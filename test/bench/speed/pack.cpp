#include <benchmark/benchmark.h>

#include <optional>
#include <stdexcept>

#include "transcripts.hpp"

namespace {

using smolqlite::bench::Transcripts;

void PackTranscripts(benchmark::State& state) {
  std::optional<Transcripts> transcripts;
  for ([[maybe_unused]] const auto iteration : state) {
    state.PauseTiming();
    transcripts.emplace();
    state.ResumeTiming();

    transcripts->Pack();
  }

  if (transcripts && transcripts->Unpacked() != 0) {
    throw std::logic_error{"smolqlite_service left rows unpacked"};
  }
}

}  // namespace

BENCHMARK(PackTranscripts)->Unit(benchmark::kMillisecond);
