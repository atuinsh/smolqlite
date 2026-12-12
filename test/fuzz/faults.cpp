#include <fuzzer/FuzzedDataProvider.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#include "fuzz/allocator.hpp"
#include "fuzz/connection.hpp"
#include "fuzz/memfs.hpp"
#include "fuzz/twin.hpp"

using smolqlite::fuzz::Conversion;
using smolqlite::fuzz::FailAllocationAt;
using smolqlite::fuzz::HasAllocationFailed;
using smolqlite::fuzz::Hazards;
using smolqlite::fuzz::Journal;
using smolqlite::fuzz::Memfs;
using smolqlite::fuzz::Outcome;
using smolqlite::fuzz::Schema;
using smolqlite::fuzz::StopFailingAllocations;
using smolqlite::fuzz::Twin;
using smolqlite::fuzz::Violation;

namespace {

constexpr int kMaxFill = 32;
constexpr int kMaxSteps = 64;
constexpr std::uint64_t kMaxCountdown = 128;

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  smolqlite::fuzz::InstallFailingAllocator();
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
                .Tolerated = [&memfs](const Outcome&) -> bool {
                  return memfs.HasFailed() || HasAllocationFailed();
                },
            }};
  const auto db = twin.Connect();
  if (!twin.Create(*db) ||
      !twin.Fill(*db, fdp.ConsumeIntegralInRange(0, kMaxFill))) {
    Violation("a table fills without faults", "");
  }

  for (int step = 0; step < kMaxSteps && fdp.remaining_bytes() > 0; ++step) {
    const auto countdown =
        fdp.ConsumeIntegralInRange<std::uint64_t>(0, kMaxCountdown);
    const bool persistent = fdp.ConsumeBool();
    if (fdp.ConsumeBool()) {
      memfs.FailAt(countdown, persistent);
    } else {
      FailAllocationAt(countdown, persistent);
    }

    const bool finished = twin.IsConverted()
                              ? twin.Step(*db)
                              : twin.Convert(*db) != Conversion::kInterrupted;
    memfs.StopFailing();
    StopFailingAllocations();
    if (!finished) {
      twin.Settle(*db);
    }

    if (!twin.Check(*db)) {
      Violation("a check runs once faults stop", "");
    }
  }

  twin.Settle(*db);
  if ((!twin.IsConverted() && twin.Convert(*db) != Conversion::kAccepted) ||
      !twin.Service(*db) || !twin.Check(*db)) {
    Violation("the final service runs without faults", "");
  }

  return 0;
}
