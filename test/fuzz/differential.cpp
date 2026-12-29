#include <fuzzer/FuzzedDataProvider.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "fuzz/connection.hpp"
#include "fuzz/memfs.hpp"
#include "fuzz/twin.hpp"

using smolqlite::fuzz::Conversion;
using smolqlite::fuzz::Hazards;
using smolqlite::fuzz::Journal;
using smolqlite::fuzz::Memfs;
using smolqlite::fuzz::Schema;
using smolqlite::fuzz::Twin;
using smolqlite::fuzz::Violation;

namespace {

constexpr int kMaxFill = 32;
constexpr int kMaxSteps = 256;
constexpr int kReopenOdds = 32;

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  smolqlite::fuzz::RegisterExtension();
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  const Memfs memfs{fdp.ConsumeIntegral<std::uint64_t>()};
  Twin twin{fdp,
            Schema::Generate(fdp, Hazards::kNone, Journal::kAny),
            {.Alters = true}};
  auto db = twin.Connect();
  if (!twin.Create(*db) ||
      !twin.Fill(*db, fdp.ConsumeIntegralInRange(0, kMaxFill)) ||
      twin.Convert(*db) != Conversion::kAccepted) {
    Violation("a supported table converts without faults", "");
  }

  for (int step = 0; step < kMaxSteps && fdp.remaining_bytes() > 0; ++step) {
    if (fdp.ConsumeIntegralInRange(0, kReopenOdds) == 0) {
      db.reset();
      twin.Forget();
      db = twin.Connect();
    } else if (!twin.Step(*db)) {
      Violation("a step runs without faults", "");
    }
  }

  twin.Settle(*db);
  if (!twin.Service(*db) || !twin.Service(*db) || !twin.Check(*db)) {
    Violation("the final service runs without faults", "");
  }

  twin.Finish(*db);

  return 0;
}
