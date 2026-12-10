#include <benchmark/benchmark.h>

#include <cstdint>
#include <format>
#include <stdexcept>

#include "transcripts.hpp"

namespace {

using smolqlite::bench::kPlain;
using smolqlite::bench::kSmolqlite;
using smolqlite::bench::Message;
using smolqlite::bench::Table;
using smolqlite::bench::Transcripts;

constexpr std::int64_t kTranscript = 25;
constexpr std::int64_t kNewGroup = 1'000'000;

void WriteTranscript(benchmark::State& state, const Table& table) {
  const Transcripts& transcripts = Transcripts::Packed();
  const auto messages = transcripts.Messages(kTranscript);
  if (messages.empty()) {
    throw std::logic_error{"the dataset has no transcript to write"};
  }

  auto insert = transcripts.Prepare(
      std::format("INSERT INTO {} (grp, ord, {}) VALUES (?1, ?2, ?3)",
                  table.Name, table.Writable));
  auto remove = transcripts.Prepare(
      std::format("DELETE FROM {} WHERE grp = ?1", table.Name));
  for ([[maybe_unused]] const auto iteration : state) {
    for (const Message& message : messages) {
      static_cast<void>(
          insert.Bind(kNewGroup, message.Ord, message.Body).Step());
    }

    state.PauseTiming();
    static_cast<void>(remove.Bind(kNewGroup).Step());
    state.ResumeTiming();
  }
}

}  // namespace

BENCHMARK_CAPTURE(WriteTranscript, plain, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(WriteTranscript, smolqlite, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
