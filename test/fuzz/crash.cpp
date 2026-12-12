#include <fuzzer/FuzzedDataProvider.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#include "fuzz/connection.hpp"
#include "fuzz/memfs.hpp"
#include "fuzz/twin.hpp"

using smolqlite::fuzz::Conversion;
using smolqlite::fuzz::Hazards;
using smolqlite::fuzz::Journal;
using smolqlite::fuzz::Memfs;
using smolqlite::fuzz::Outcome;
using smolqlite::fuzz::Schema;
using smolqlite::fuzz::Twin;
using smolqlite::fuzz::Violation;

namespace {

constexpr int kMaxFill = 32;
constexpr int kMaxCrashes = 4;
constexpr int kStepsPerCrash = 32;
constexpr std::uint64_t kMaxEvents = 256;

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  smolqlite::fuzz::RegisterExtension();
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  Memfs memfs{fdp.ConsumeIntegral<std::uint64_t>()};
  Twin twin{fdp,
            Schema::Generate(fdp, Hazards::kNone, Journal::kDurable),
            {
                .AtomicPairs = true,
                .TrackCommits = true,
                .Tolerated = [&memfs](const Outcome&) -> bool {
                  return memfs.HasCrashed();
                },
            }};
  auto db = twin.Connect();
  if (!twin.Create(*db) ||
      !twin.Fill(*db, fdp.ConsumeIntegralInRange(0, kMaxFill))) {
    Violation("a table fills without faults", "");
  }

  for (int crash = 0; crash < kMaxCrashes && fdp.remaining_bytes() > 0;
       ++crash) {
    memfs.CrashAt(fdp.ConsumeIntegralInRange<std::uint64_t>(0, kMaxEvents));
    bool running =
        twin.IsConverted() || twin.Convert(*db) != Conversion::kInterrupted;
    for (int step = 0;
         running && step < kStepsPerCrash && fdp.remaining_bytes() > 0;
         ++step) {
      running = twin.Step(*db);
    }

    if (!memfs.HasCrashed()) {
      continue;
    }

    db.reset();
    memfs.Recover();
    db = twin.Connect();
    twin.Recovered(*db);
  }

  memfs.CancelCrash();
  twin.Settle(*db);
  if ((!twin.IsConverted() && twin.Convert(*db) != Conversion::kAccepted) ||
      !twin.Service(*db) || !twin.Check(*db)) {
    Violation("the final service runs without faults", "");
  }

  return 0;
}
