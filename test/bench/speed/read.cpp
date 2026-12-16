#include <benchmark/benchmark.h>

#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "dataset.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlutils/db.hpp"
#include "tiers/tiers.hpp"

namespace {

using smolqlite::bench::Dataset;
using smolqlite::bench::kBlobs;
using smolqlite::bench::kChat;
using smolqlite::bench::kDefaultTier;
using smolqlite::bench::kPlain;
using smolqlite::bench::kSmolqlite;
using smolqlite::bench::kTranscripts;
using smolqlite::bench::Source;
using smolqlite::bench::Table;
using smolqlite::bench::Tier;
using smolqlite::sqlutils::Db;

auto Bytes(sqlextpp::Cursor rows) -> std::size_t {
  std::size_t bytes = 0;
  for (const auto& row : rows) {
    bytes += row.Blob(0).value_or(std::span<const std::byte>{}).size();
  }
  return bytes;
}

void ScanGroup(benchmark::State& state, const Dataset& dataset,
               const Table& table) {
  auto query = dataset.Prepare(std::format(
      "SELECT body FROM {} WHERE grp = ?1 ORDER BY ord", table.Name));
  for ([[maybe_unused]] const auto iteration : state) {
    benchmark::DoNotOptimize(Bytes(query.Open(dataset.MiddleGroup())));
  }
}

void LookupRow(benchmark::State& state, const Dataset& dataset,
               const Table& table) {
  auto query = dataset.Prepare(std::format(
      "SELECT body FROM {} WHERE grp = ?1 AND ord = ?2", table.Name));
  for ([[maybe_unused]] const auto iteration : state) {
    benchmark::DoNotOptimize(
        Bytes(query.Open(dataset.MiddleGroup(), dataset.MiddleOrd())));
  }
}

void ReadGroup(benchmark::State& state, const Source& source,
               const Table& table, const Db::Tier& tier) {
  ScanGroup(state, Dataset::Packed(source, tier), table);
}

void ReadRow(benchmark::State& state, const Source& source, const Table& table,
             const Db::Tier& tier) {
  LookupRow(state, Dataset::Packed(source, tier), table);
}

void CheckInline(const Dataset& dataset) {
  auto packed = dataset.Prepare(
      "SELECT 1 FROM smolqlite WHERE body_inline IS x'' LIMIT 1");
  if (packed.Open().Step()) {
    throw std::logic_error{"inline read dataset contains packed rows"};
  }
  if (const auto mismatch = dataset.Mismatches()) {
    throw std::logic_error{*mismatch};
  }
}

void ReadInlineGroup(benchmark::State& state, const Source& source) {
  const Dataset dataset{source, kDefaultTier};
  CheckInline(dataset);
  ScanGroup(state, dataset, kSmolqlite);
}

void ReadInlineRow(benchmark::State& state, const Source& source) {
  const Dataset dataset{source, kDefaultTier};
  CheckInline(dataset);
  LookupRow(state, dataset, kSmolqlite);
}

}  // namespace

BENCHMARK_CAPTURE(ReadGroup, transcripts_plain, kTranscripts, kPlain,
                  kDefaultTier)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, transcripts_smolqlite_16KiB_zstd3, kTranscripts,
                  kSmolqlite, Tier(16, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, transcripts_smolqlite_64KiB_zstd3, kTranscripts,
                  kSmolqlite, Tier(64, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, transcripts_smolqlite_256KiB_zstd3, kTranscripts,
                  kSmolqlite, Tier(256, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, transcripts_smolqlite_256KiB_zstd19, kTranscripts,
                  kSmolqlite, Tier(256, 19))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, chat_plain, kChat, kPlain, kDefaultTier)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, chat_smolqlite_256KiB_zstd3, kChat, kSmolqlite,
                  Tier(256, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, blobs_plain, kBlobs, kPlain, kDefaultTier)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadGroup, blobs_smolqlite_256KiB_zstd3, kBlobs, kSmolqlite,
                  Tier(256, 3))
    ->Unit(benchmark::kMicrosecond);

BENCHMARK_CAPTURE(ReadRow, transcripts_plain, kTranscripts, kPlain,
                  kDefaultTier)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, transcripts_smolqlite_16KiB_zstd3, kTranscripts,
                  kSmolqlite, Tier(16, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, transcripts_smolqlite_64KiB_zstd3, kTranscripts,
                  kSmolqlite, Tier(64, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, transcripts_smolqlite_256KiB_zstd3, kTranscripts,
                  kSmolqlite, Tier(256, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, transcripts_smolqlite_256KiB_zstd19, kTranscripts,
                  kSmolqlite, Tier(256, 19))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, chat_plain, kChat, kPlain, kDefaultTier)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, chat_smolqlite_256KiB_zstd3, kChat, kSmolqlite,
                  Tier(256, 3))
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, blobs_plain, kBlobs, kPlain, kDefaultTier)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadRow, blobs_smolqlite_256KiB_zstd3, kBlobs, kSmolqlite,
                  Tier(256, 3))
    ->Unit(benchmark::kMicrosecond);

BENCHMARK_CAPTURE(ReadInlineGroup, transcripts, kTranscripts)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadInlineGroup, chat, kChat)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadInlineGroup, blobs, kBlobs)
    ->Unit(benchmark::kMicrosecond);

BENCHMARK_CAPTURE(ReadInlineRow, transcripts, kTranscripts)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadInlineRow, chat, kChat)->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(ReadInlineRow, blobs, kBlobs)->Unit(benchmark::kMicrosecond);
