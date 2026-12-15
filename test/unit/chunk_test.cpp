#include <catch2/catch_amalgamated.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <variant>

#include "smolqlite/buffer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/sql3/string.hpp"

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

  smolqlite::ZstdDecoder decoder;
  CHECK_THROWS_WITH(smolqlite::Chunk::Decode(stored, decoder),
                    Catch::Matchers::ContainsSubstring(
                        std::format("text encoding {}", encoding)));
}

TEST_CASE("Chunk::Decode returns text in the encoding it was encoded with") {
  const auto encoding =
      GENERATE(sqlextpp::TextEncoding::kUtf8, sqlextpp::TextEncoding::kUtf16le,
               sqlextpp::TextEncoding::kUtf16be);
  CAPTURE(encoding);
  constexpr std::array kBytes = {std::byte{0x41}, std::byte{0x00}};
  const std::array rows = {
      smolqlite::Chunk::OrderedRow{
          .Order = 1,
          .Value = {sqlextpp::StorageClass::kBlob, kBytes, encoding},
      },
      smolqlite::Chunk::OrderedRow{
          .Order = 2,
          .Value = {sqlextpp::StorageClass::kText, kBytes, encoding},
      },
  };

  smolqlite::ZstdCompressor zstd{1};
  const auto stored = smolqlite::Chunk::Of(rows).Encode(zstd);

  smolqlite::ZstdDecoder decoder;
  const auto chunk = smolqlite::Chunk::Decode(stored, decoder);
  const auto row = chunk.Find(2);
  const auto* const text =
      row ? std::get_if<sqlextpp::EncodedTextView>(&*row) : nullptr;
  REQUIRE(text != nullptr);
  CHECK(text->Encoding == encoding);
}

TEST_CASE("Chunk::Of refuses text rows in different encodings") {
  constexpr std::array kBytes = {std::byte{0x41}, std::byte{0x00}};
  const std::array rows = {
      smolqlite::Chunk::OrderedRow{
          .Order = 1,
          .Value =
              {
                  sqlextpp::StorageClass::kText,
                  kBytes,
                  sqlextpp::TextEncoding::kUtf16le,
              },
      },
      smolqlite::Chunk::OrderedRow{
          .Order = 2,
          .Value =
              {
                  sqlextpp::StorageClass::kText,
                  kBytes,
                  sqlextpp::TextEncoding::kUtf16be,
              },
      },
  };

  CHECK_THROWS_WITH(smolqlite::Chunk::Of(rows),
                    Catch::Matchers::ContainsSubstring("mixes text encodings"));
}
