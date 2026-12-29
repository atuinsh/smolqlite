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

constexpr int kMaxFill = 8;
constexpr int kMaxSteps = 12;

/// The input's schema, with settings under which a megabyte of rows is cheap.
[[nodiscard]] auto Roomy(FuzzedDataProvider& fdp) -> Schema {
  constexpr int kPageSize = 4096;
  constexpr int kCacheSize = -8000;
  Schema schema = Schema::Generate(fdp, Hazards::kNone, Journal::kAny);
  schema.PageSize = kPageSize;
  schema.CacheSize = kCacheSize;
  schema.Dictionary = false;
  // Every bulk write is a REPLACE, which leaks chunks without this (#130).
  schema.RecursiveTriggers = true;
  return schema;
}

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  smolqlite::fuzz::RegisterExtension();
  return 0;
}

/// Let smolqlite train its own dictionary, then keep writing and packing.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  const Memfs memfs{fdp.ConsumeIntegral<std::uint64_t>()};
  Twin twin{fdp, Roomy(fdp), {.Alters = true}};
  const auto db = twin.Connect();
  if (!twin.Create(*db) ||
      !twin.Fill(*db, fdp.ConsumeIntegralInRange(0, kMaxFill)) ||
      twin.Convert(*db) != Conversion::kAccepted || !twin.WriteBulk(*db) ||
      !twin.Service(*db)) {
    Violation("a supported table fills without faults", "");
  }

  for (int step = 0; step < kMaxSteps && fdp.remaining_bytes() > 0; ++step) {
    const bool bulk = fdp.ConsumeIntegralInRange(0, kMaxSteps) == 0;
    if (!(bulk ? twin.WriteBulk(*db) : twin.Step(*db))) {
      Violation("a step runs without faults", "");
    }
  }

  twin.Settle(*db);
  twin.Finish(*db);
  return 0;
}
