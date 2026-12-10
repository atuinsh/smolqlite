#ifndef SMOLQLITE_CODSPEED_BENCHMARK_HPP
#define SMOLQLITE_CODSPEED_BENCHMARK_HPP

#include <catch2/catch_amalgamated.hpp>

#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace smolqlite::codspeed {

class Benchmark final {
 public:
  explicit Benchmark(
      std::string_view name,
      std::source_location where = std::source_location::current());

  explicit operator bool() const noexcept { return true; }

  template <class Fn>
  auto operator=(Fn function) -> Benchmark& {
    Run(Catch::Benchmark::Detail::BenchmarkFunction{std::move(function)});
    return *this;
  }

 private:
  void Run(Catch::Benchmark::Detail::BenchmarkFunction function);

  std::string name_;
  std::source_location where_;
};

}  // namespace smolqlite::codspeed

#define CODSPEED_BENCHMARK(name)                                 \
  if (::smolqlite::codspeed::Benchmark codspeed_benchmark{name}) \
  codspeed_benchmark = [&]

#endif
