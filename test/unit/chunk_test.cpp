#include <catch2/catch_amalgamated.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>

#include "smolqlite/buffer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"

namespace {

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kEncodingOffset = 4;

}  // namespace

TEST_CASE("Chunk::Decode refuses a text encoding its format does not know") {
  const auto encoding = GENERATE(std::uint8_t{3}, std::uint8_t{255});
  CAPTURE(encoding);
  std::array<std::byte, kHeaderBytes> decoded{};
  decoded.front() = std::byte{1};
  decoded.at(kEncodingOffset) = std::byte{encoding};

  smolqlite::ZstdCompressor zstd{1};
  smolqlite::ByteBuffer stored(1 + zstd.CompressBound(decoded.size()));
  stored.front() = std::byte{smolqlite::Chunk::kFormat};
  stored.resize(1 +
                zstd.Compress(decoded, std::span{stored}.subspan(1)).size());

  CHECK_THROWS_WITH(smolqlite::Chunk::Decode(stored, zstd),
                    Catch::Matchers::ContainsSubstring(
                        std::format("text encoding {}", encoding)));
}
