#include <fuzzer/FuzzedDataProvider.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "smolqlite/buffer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"

namespace {

/// Frame `bytes` the way smolqlite stores a chunk, so decoding gets past zstd
/// and into the chunk's own layout.
[[nodiscard]] auto Framed(std::span<const std::byte> bytes)
    -> smolqlite::ByteBuffer {
  smolqlite::ZstdCompressor zstd{1};
  smolqlite::ByteBuffer stored(1 + zstd.CompressBound(bytes.size()));
  stored.front() = std::byte{smolqlite::Chunk::kFormat};
  const auto frame = zstd.Compress(bytes, std::span{stored}.subspan(1));
  stored.resize(1 + frame.size());
  return stored;
}

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  const bool framed = fdp.ConsumeBool();
  const auto probe = fdp.ConsumeIntegral<std::int64_t>();
  const auto rest = fdp.ConsumeRemainingBytes<std::byte>();
  const smolqlite::ByteBuffer stored =
      framed ? Framed(rest) : smolqlite::ByteBuffer(rest.begin(), rest.end());

  smolqlite::ZstdDecoder decoder;
  try {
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
