#include "codspeed/benchmark.hpp"

#include <instrument_hooks/core.h>
#include <unistd.h>
#include <catch2/catch_amalgamated.hpp>

#include <cstdint>
#include <cstdlib>
#include <format>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace smolqlite::codspeed {

namespace {

using Catch::Benchmark::Chronometer;
using Catch::Benchmark::Detail::BenchmarkFunction;
using Catch::Benchmark::Detail::ChronometerConcept;

void Check(std::uint8_t status, std::string_view call) {
  if (status != 0) {
    throw std::runtime_error{
        std::format("{} failed with status {}", call, status)};
  }
}

class Uncounted final : public ChronometerConcept {
 public:
  void start() override {}
  void finish() override {}
};

class Counted final : public ChronometerConcept {
 public:
  explicit Counted(InstrumentHooks* hooks) : hooks_{hooks} {}

  void start() override {
    ++windows_;
    Check(instrument_hooks_start_benchmark_inline(hooks_),
          "instrument_hooks_start_benchmark");
  }

  void finish() override {
    Check(instrument_hooks_stop_benchmark_inline(hooks_),
          "instrument_hooks_stop_benchmark");
  }

  [[nodiscard]] auto Windows() const noexcept -> int { return windows_; }

 private:
  InstrumentHooks* hooks_;
  int windows_ = 0;
};

[[gnu::noinline]] void
__codspeed_root_frame__Run(  // NOLINT(bugprone-reserved-identifier,readability-identifier-naming)
    const BenchmarkFunction& function, Chronometer meter) {
  function(meter);
}

class Runner final {
 public:
  [[nodiscard]] static auto Get() -> const Runner& {
    static const Runner kRunner;
    return kRunner;
  }

  [[nodiscard]] auto IsInstrumented() const -> bool {
    return instrument_hooks_is_instrumented(hooks_.get());
  }

  void Measure(const std::string& uri,
               const BenchmarkFunction& function) const {
    Uncounted uncounted;
    function(Chronometer{uncounted, 1});

    Counted counted{hooks_.get()};
    __codspeed_root_frame__Run(function, Chronometer{counted, 1});
    if (counted.Windows() != 1) {
      throw std::logic_error{
          std::format("{} called meter.measure {} times instead of once", uri,
                      counted.Windows())};
    }

    Check(instrument_hooks_set_executed_benchmark(hooks_.get(), getpid(),
                                                  uri.c_str()),
          "instrument_hooks_set_executed_benchmark");
  }

 private:
  Runner() : hooks_{instrument_hooks_init(), &instrument_hooks_deinit} {
    if (!hooks_) {
      throw std::runtime_error{"instrument_hooks_init failed"};
    }

    if (!IsInstrumented()) {
      return;
    }

    const char* const mode = std::getenv("CODSPEED_RUNNER_MODE");
    if (mode != nullptr && std::string_view{mode} == "walltime") {
      throw std::runtime_error{
          "CodSpeed's walltime mode is not supported; run these benchmarks in "
          "simulation mode"};
    }

    const std::string version =
        std::format("{}.{}.{}", CATCH_VERSION_MAJOR, CATCH_VERSION_MINOR,
                    CATCH_VERSION_PATCH);
    Check(instrument_hooks_set_integration(hooks_.get(), "catch2",
                                           version.c_str()),
          "instrument_hooks_set_integration");
  }

  std::unique_ptr<InstrumentHooks, decltype(&instrument_hooks_deinit)> hooks_;
};

}  // namespace

Benchmark::Benchmark(std::string_view name, std::source_location where)
    : name_{name}, where_{where} {}

void Benchmark::Run(BenchmarkFunction function) {
  if (Catch::getCurrentContext().getConfig()->skipBenchmarks()) {
    return;
  }

  const Runner& runner = Runner::Get();
  if (!runner.IsInstrumented()) {
    Catch::Benchmark::Benchmark{std::move(name_), std::move(function)}.run();
    return;
  }

  runner.Measure(
      std::format("{}::{}::{}", where_.file_name(),
                  Catch::getResultCapture().getCurrentTestName(), name_),
      function);
}

}  // namespace smolqlite::codspeed
