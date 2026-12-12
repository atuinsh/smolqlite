#include <benchmark/benchmark.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "dataset.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "tiers/tiers.hpp"

namespace {

using smolqlite::bench::Dataset;
using smolqlite::bench::kBlobs;
using smolqlite::bench::kChat;
using smolqlite::bench::kDefaultTier;
using smolqlite::bench::kPlain;
using smolqlite::bench::kSmolqlite;
using smolqlite::bench::kTranscripts;
using smolqlite::bench::Row;
using smolqlite::bench::Source;
using smolqlite::bench::Table;

constexpr std::int64_t kNewGroup = 1'000'000'000;

void WriteGroup(benchmark::State& state, const Source& source,
                const Table& table) {
  const Dataset& dataset = Dataset::Packed(source, kDefaultTier);
  const auto rows = dataset.Rows(dataset.MiddleGroup());
  auto insert = dataset.Prepare(
      std::format("INSERT INTO {} (grp, ord, {}) VALUES (?1, ?2, ?3)",
                  table.Name, table.Writable));
  auto remove =
      dataset.Prepare(std::format("DELETE FROM {} WHERE grp = ?1", table.Name));
  for ([[maybe_unused]] const auto iteration : state) {
    for (const Row& row : rows) {
      std::visit(
          [&](const auto& body) -> void {
            insert.Open(kNewGroup, row.Ord, body).Exec();
          },
          row.Body);
    }

    state.PauseTiming();
    remove.Open(kNewGroup).Exec();
    state.ResumeTiming();
  }
}

}  // namespace

BENCHMARK_CAPTURE(WriteGroup, transcripts_plain, kTranscripts, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(WriteGroup, transcripts_smolqlite, kTranscripts, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(WriteGroup, chat_plain, kChat, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(WriteGroup, chat_smolqlite, kChat, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(WriteGroup, blobs_plain, kBlobs, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(WriteGroup, blobs_smolqlite, kBlobs, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
