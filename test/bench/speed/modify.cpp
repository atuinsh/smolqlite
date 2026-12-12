#include <benchmark/benchmark.h>

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "dataset.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/transaction.hpp"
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

template <std::invocable Change>
void RolledBack(benchmark::State& state, const Dataset& dataset,
                Change change) {
  std::optional<sqlextpp::Transaction> transaction{std::in_place,
                                                   dataset.Connection()};
  for ([[maybe_unused]] const auto iteration : state) {
    change();

    state.PauseTiming();
    transaction.reset();
    transaction.emplace(dataset.Connection());
    state.ResumeTiming();
  }
}

void UpdateRow(benchmark::State& state, const Source& source,
               const Table& table) {
  const Dataset& dataset = Dataset::Packed(source, kDefaultTier);
  const std::int64_t group = dataset.MiddleGroup();
  const std::int64_t ord = dataset.MiddleOrd();
  const auto rows = dataset.Rows(group);
  const auto row = std::ranges::find(rows, ord, &Row::Ord);
  if (row == rows.end()) {
    throw std::logic_error{"the middle group lost its middle row"};
  }

  auto update = dataset.Prepare(
      std::format("UPDATE {} SET {} = ?3 WHERE grp = ?1 AND ord = ?2",
                  table.Name, table.Writable));
  RolledBack(state, dataset, [&] -> void {
    std::visit(
        [&](const auto& body) -> void { update.Open(group, ord, body).Exec(); },
        row->Body);
  });
}

void DeleteRow(benchmark::State& state, const Source& source,
               const Table& table) {
  const Dataset& dataset = Dataset::Packed(source, kDefaultTier);
  auto remove = dataset.Prepare(
      std::format("DELETE FROM {} WHERE grp = ?1 AND ord = ?2", table.Name));
  RolledBack(state, dataset, [&] -> void {
    remove.Open(dataset.MiddleGroup(), dataset.MiddleOrd()).Exec();
  });
}

void DeleteGroup(benchmark::State& state, const Source& source,
                 const Table& table) {
  const Dataset& dataset = Dataset::Packed(source, kDefaultTier);
  auto remove =
      dataset.Prepare(std::format("DELETE FROM {} WHERE grp = ?1", table.Name));
  RolledBack(state, dataset,
             [&] -> void { remove.Open(dataset.MiddleGroup()).Exec(); });
}

}  // namespace

BENCHMARK_CAPTURE(UpdateRow, transcripts_plain, kTranscripts, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(UpdateRow, transcripts_smolqlite, kTranscripts, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(UpdateRow, chat_plain, kChat, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(UpdateRow, chat_smolqlite, kChat, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(UpdateRow, blobs_plain, kBlobs, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(UpdateRow, blobs_smolqlite, kBlobs, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);

BENCHMARK_CAPTURE(DeleteRow, transcripts_plain, kTranscripts, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteRow, transcripts_smolqlite, kTranscripts, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteRow, chat_plain, kChat, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteRow, chat_smolqlite, kChat, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteRow, blobs_plain, kBlobs, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteRow, blobs_smolqlite, kBlobs, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);

BENCHMARK_CAPTURE(DeleteGroup, transcripts_plain, kTranscripts, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteGroup, transcripts_smolqlite, kTranscripts, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteGroup, chat_plain, kChat, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteGroup, chat_smolqlite, kChat, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteGroup, blobs_plain, kBlobs, kPlain)
    ->Unit(benchmark::kMicrosecond);
BENCHMARK_CAPTURE(DeleteGroup, blobs_smolqlite, kBlobs, kSmolqlite)
    ->Unit(benchmark::kMicrosecond);
