#include "fuzz/phrases.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>

#include "fuzz/connection.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"

namespace smolqlite::fuzz {

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto PhraseBytes(std::uint64_t seed, std::size_t size) -> std::string {
  constexpr std::array<std::string_view, 6> kPhrases = {
      "the build finished without warnings after ",
      "tool call returned an empty result for id ",
      "error: expected a value of type integer at ",
      "running the test suite again with the seed ",
      "wrote the updated file to the directory at ",
      "assistant message continues the session of ",
  };
  std::mt19937_64 rng{seed};
  std::string bytes;
  while (bytes.size() < size) {
    bytes += kPhrases.at(rng() % kPhrases.size());
    const auto words = 1 + (rng() % 8);
    for (std::uint64_t word = 0; word < words; ++word) {
      bytes += std::format("{:016x}", rng());
    }

    bytes += '\n';
  }

  bytes.resize(size);
  return bytes;
}

auto TrainedDictionary() -> const DictionaryRow& {
  // Few samples, because a build with CMPLOG takes seconds to train on more and
  // then misses AFL's startup timeout.
  static const DictionaryRow kRow = [] -> DictionaryRow {
    constexpr std::uint64_t kSamples = 64;
    constexpr std::size_t kSampleBytes = 512;
    constexpr std::size_t kDictionaryBytes = 4096;
    ZstdTrainer trainer;
    for (std::uint64_t seed = 0; seed < kSamples; ++seed) {
      const std::string sample = PhraseBytes(seed, kSampleBytes);
      trainer.Add(std::as_bytes(std::span{sample}));
    }

    const auto dictionary = trainer.Train(kDictionaryBytes);
    if (!dictionary) {
      Violation("a dictionary trains on phrases", "");
    }

    const auto bytes = dictionary->Bytes();
    return {
        .Id = dictionary->Id().Value(),
        .Data = {reinterpret_cast<const char*>(bytes.data()), bytes.size()},
    };
  }();
  return kRow;
}

}  // namespace smolqlite::fuzz
