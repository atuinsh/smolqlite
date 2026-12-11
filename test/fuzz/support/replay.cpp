#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <print>
#include <random>
#include <span>
#include <string>
#include <vector>

extern "C" auto LLVMFuzzerInitialize(int* argc, char*** argv) -> int;
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int;

namespace {

constexpr int kRandomInputs = 200;
constexpr std::size_t kMaxRandomBytes = 4096;

void Replay(const std::vector<std::uint8_t>& input) {
  static_cast<void>(LLVMFuzzerTestOneInput(input.data(), input.size()));
}

auto ReplayAll(int argc, char** argv) -> int {
  static_cast<void>(LLVMFuzzerInitialize(&argc, &argv));
  const std::span arguments{argv, static_cast<std::size_t>(argc)};
  for (const char* path : arguments.subspan(1)) {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
      std::println(stderr, "cannot read {}", path);
      return 1;
    }

    Replay({std::istreambuf_iterator<char>{file}, {}});
  }

  if (arguments.size() > 1) {
    return 0;
  }

  // NOLINTNEXTLINE(bugprone-random-generator-seed)
  std::mt19937_64 rng{0};
  for (int run = 0; run < kRandomInputs; ++run) {
    std::vector<std::uint8_t> input(rng() % kMaxRandomBytes);
    for (auto& byte : input) {
      byte = static_cast<std::uint8_t>(rng());
    }

    Replay(input);
  }

  return 0;
}

}  // namespace

/// Replay each input file named on the command line, or, with none, inputs
/// drawn from a fixed seed so a test run stays reproducible.
auto main(int argc, char** argv) -> int {
  try {
    return ReplayAll(argc, argv);
  } catch (const std::exception& err) {
    std::fputs(err.what(), stderr);
    std::fputc('\n', stderr);
    return 1;
  }
}
