#ifndef SMOLQLITE_FUZZ_PHRASES_HPP
#define SMOLQLITE_FUZZ_PHRASES_HPP

#include <cstddef>
#include <cstdint>
#include <string>

namespace smolqlite::fuzz {

/// `size` bytes of phrases that every seed shares, with random hex between
/// them. Short values barely shrink without a dictionary trained on others.
[[nodiscard]] auto PhraseBytes(std::uint64_t seed, std::size_t size)
    -> std::string;

struct DictionaryRow {
  std::int64_t Id;
  std::string Data;
};

/// A dictionary trained on `PhraseBytes`, as smolqlite stores it.
///
/// The first call trains it, so make that call before any allocation can fail.
[[nodiscard]] auto TrainedDictionary() -> const DictionaryRow&;

}  // namespace smolqlite::fuzz

#endif  // SMOLQLITE_FUZZ_PHRASES_HPP
