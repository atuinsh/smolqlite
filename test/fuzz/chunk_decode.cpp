#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "fuzz/connection.hpp"
#include "fuzz/phrases.hpp"
#include "smolqlite/buffer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"

using smolqlite::fuzz::Violation;

namespace {

[[nodiscard]] auto Dictionary() -> const smolqlite::ZstdDictionary& {
  static const smolqlite::ZstdDictionary kDictionary = [] -> auto {
    const auto bytes =
        std::as_bytes(std::span{smolqlite::fuzz::TrainedDictionary().Data});
    return smolqlite::ZstdDictionary{{bytes.begin(), bytes.end()}};
  }();
  return kDictionary;
}

/// Loads the dictionary that frames need, or finds it gone.
struct Dictionaries {
  bool Present;

  [[nodiscard]] auto Load() const -> std::optional<smolqlite::ZstdDictionary> {
    return Present ? std::optional{Dictionary()} : std::nullopt;
  }
};

/// Frame `bytes` the way smolqlite stores a chunk, so decoding gets past zstd
/// and into the chunk's own layout.
[[nodiscard]] auto Framed(std::span<const std::byte> bytes, bool dictionary)
    -> smolqlite::ByteBuffer {
  smolqlite::ZstdCompressor zstd{1};
  if (dictionary) {
    zstd.CompressWith(Dictionary());
  }

  smolqlite::ByteBuffer stored(1 + zstd.CompressBound(bytes.size()));
  stored.front() = std::byte{smolqlite::Chunk::kFormat};
  const auto frame = zstd.Compress(bytes, std::span{stored}.subspan(1));
  stored.resize(1 + frame.size());
  return stored;
}

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  static_cast<void>(Dictionary());
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  constexpr unsigned kFramed = 1;
  constexpr unsigned kWithDictionary = 2;
  constexpr unsigned kDictionaryGone = 4;
  const auto mode = fdp.ConsumeIntegral<std::uint8_t>();
  const bool framed = (mode & kFramed) != 0;
  const bool gone = (mode & kDictionaryGone) != 0;
  const auto probe = fdp.ConsumeIntegral<std::int64_t>();
  const auto rest = fdp.ConsumeRemainingBytes<std::byte>();
  const smolqlite::ByteBuffer stored =
      framed ? Framed(rest, (mode & kWithDictionary) != 0)
             : smolqlite::ByteBuffer(rest.begin(), rest.end());

  smolqlite::ZstdDecoder decoder{Dictionaries{.Present = !gone}};
  try {
    if (framed && !std::ranges::equal(
                      smolqlite::Chunk::Decompress(stored, decoder), rest)) {
      Violation("a frame decompresses to what it holds", "");
    }

    const auto chunk = smolqlite::Chunk::Decode(stored, decoder);
    if (const auto row = chunk.Find(probe)) {
      static_cast<void>(row->Bytes().size());
    }
  } catch (const smolqlite::CorruptChunk&) {
    return 0;
  } catch (const smolqlite::OversizedChunk&) {
    return 0;
  }

  return 0;
}
