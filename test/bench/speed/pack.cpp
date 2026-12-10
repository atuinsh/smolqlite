#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <deque>

#include "codspeed/benchmark.hpp"
#include "transcripts.hpp"

using smolqlite::bench::Transcripts;

TEST_CASE("pack transcripts") {
  CODSPEED_BENCHMARK("smolqlite")(Catch::Benchmark::Chronometer meter)->void {
    std::deque<Transcripts> runs(static_cast<std::size_t>(meter.runs()));
    meter.measure(
        [&](int run) -> void { runs[static_cast<std::size_t>(run)].Pack(); });

    for (const Transcripts& transcripts : runs) {
      REQUIRE(transcripts.Unpacked() == 0);
    }
  };
}
