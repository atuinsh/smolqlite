#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <print>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

extern "C" auto LLVMFuzzerInitialize(int* argc, char*** argv) -> int;
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int;

namespace {

constexpr int kRandomInputs = 200;
constexpr std::string_view kSeeded = "--seeded";
constexpr std::size_t kMaxRandomBytes = 4096;

void Replay(const std::vector<std::uint8_t>& input) {
  static_cast<void>(LLVMFuzzerTestOneInput(input.data(), input.size()));
}

[[nodiscard]] auto ReplayFile(const std::filesystem::path& path) -> bool {
  std::ifstream file{path, std::ios::binary};
  if (!file) {
    std::println(stderr, "cannot read {}", path.string());
    return false;
  }

  Replay({std::istreambuf_iterator<char>{file}, {}});
  return true;
}

/// Replay every file under `directory`, in name order so runs repeat.
[[nodiscard]] auto ReplayDirectory(const std::filesystem::path& directory)
    -> bool {
  auto files =
      std::filesystem::recursive_directory_iterator{directory} |
      std::views::filter(
          [](const auto& entry) -> bool { return entry.is_regular_file(); }) |
      std::views::transform([](const auto& entry) -> std::filesystem::path {
        return entry.path();
      }) |
      std::ranges::to<std::vector>();
  std::ranges::sort(files);
  return std::ranges::all_of(files, ReplayFile);
}

/// The count in `--seeded=<count>`, or the default for a plain `--seeded`.
[[nodiscard]] auto RandomInputs(std::string_view argument) -> int {
  argument.remove_prefix(kSeeded.size());
  return argument.empty() ? kRandomInputs
                          : std::stoi(std::string{argument.substr(1)});
}

auto ReplayAll(int argc, char** argv) -> int {
  static_cast<void>(LLVMFuzzerInitialize(&argc, &argv));
  const std::span arguments{argv, static_cast<std::size_t>(argc)};
  const auto is_seeded = [](std::string_view argument) -> bool {
    return argument.starts_with(kSeeded);
  };
  const auto paths = arguments.subspan(1) |
                     std::views::filter(std::not_fn(is_seeded)) |
                     std::ranges::to<std::vector<std::filesystem::path>>();
  for (const auto& path : paths) {
    const bool replayed = std::filesystem::is_directory(path)
                              ? ReplayDirectory(path)
                              : ReplayFile(path);
    if (!replayed) {
      return 1;
    }
  }

  const auto seeded = std::ranges::find_if(arguments, is_seeded);
  if (!paths.empty() && seeded == arguments.end()) {
    return 0;
  }

  const int runs =
      seeded == arguments.end() ? kRandomInputs : RandomInputs(*seeded);

  // NOLINTNEXTLINE(bugprone-random-generator-seed)
  std::mt19937_64 rng{0};
  for (int run = 0; run < runs; ++run) {
    std::vector<std::uint8_t> input(rng() % kMaxRandomBytes);
    for (auto& byte : input) {
      byte = static_cast<std::uint8_t>(rng());
    }

    Replay(input);
  }

  return 0;
}

}  // namespace

/// Replay each input file named on the command line and every file under each
/// directory named; with none, or with `--seeded[=<count>]`, also replay
/// inputs drawn from a fixed seed so a test run stays reproducible.
auto main(int argc, char** argv) -> int {
  try {
    return ReplayAll(argc, argv);
  } catch (const std::exception& err) {
    std::fputs(err.what(), stderr);
    std::fputc('\n', stderr);
    return 1;
  }
}
