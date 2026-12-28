#include <catch2/catch_amalgamated.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "smolqlite/buffer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/sql3/string.hpp"

namespace {

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kEncodingOffset = 4;

}  // namespace

TEST_CASE("Chunk::Find handles gaps and the full range of SQLite orders") {
  constexpr auto kFirst = std::numeric_limits<std::int64_t>::min();
  constexpr auto kLast = std::numeric_limits<std::int64_t>::max();
  constexpr std::array kBytes = {std::byte{1}, std::byte{2}};
  const std::array rows = {
      smolqlite::Chunk::OrderedRow{.Order = kFirst, .Value = std::span{kBytes}},
      smolqlite::Chunk::OrderedRow{
          .Order = kFirst + 1,
          .Value = std::span{kBytes}.first(1),
      },
      smolqlite::Chunk::OrderedRow{.Order = kLast, .Value = std::span{kBytes}},
  };
  const auto chunk = smolqlite::Chunk::Of(rows);

  const auto row = chunk.Find(kFirst + 1);
  CHECK((row && row->Bytes().size() == 1));
  CHECK_FALSE(chunk.Find(kFirst + 2));
  CHECK_FALSE(chunk.Find(kLast - 1));
  CHECK(chunk.Find(kLast).has_value());
}

TEST_CASE("Chunk::Find returns each row of a gapped chunk in any sequence") {
  constexpr std::array kOrders = {
      std::byte{10},
      std::byte{25},
      std::byte{26},
      std::byte{90},
  };
  const auto sequence = GENERATE(as<std::vector<std::int64_t>>{},
                                 std::vector<std::int64_t>{10, 25, 26, 90},
                                 std::vector<std::int64_t>{90, 26, 25, 10},
                                 std::vector<std::int64_t>{25, 25, 90, 10, 26});
  CAPTURE(sequence);
  const auto rows =
      kOrders |
      std::views::transform(
          [](const std::byte& order) -> smolqlite::Chunk::OrderedRow {
            return {
                .Order = std::to_integer<std::int64_t>(order),
                .Value = std::span{&order, 1},
            };
          }) |
      std::ranges::to<std::vector>();
  const auto chunk = smolqlite::Chunk::Of(rows);

  for (const std::int64_t order : sequence) {
    CAPTURE(order);
    const auto row = chunk.Find(order);
    CHECK((row && row->Bytes().front() == static_cast<std::byte>(order)));
    CHECK_FALSE(chunk.Find(order + 2));
  }
}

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

TEST_CASE("Chunk::Row only accepts text and blobs") {
  const auto type =
      GENERATE(sqlextpp::StorageClass::kInteger, sqlextpp::StorageClass::kReal,
               sqlextpp::StorageClass::kNull);
  CAPTURE(type);
  CHECK_THROWS_AS(
      smolqlite::Chunk::Row(type, {}, sqlextpp::TextEncoding::kUtf8),
      sqlextpp::exception::TypeMismatch);
}

TEST_CASE("Chunk::Of reports the first duplicate or decreasing order") {
  using Row = smolqlite::Chunk::OrderedRow;
  const auto order = GENERATE(7, 6);
  const std::span<const std::byte> blob{};
  const std::array rows = {
      Row{.Order = 1, .Value = blob},
      Row{.Order = 7, .Value = blob},
      Row{.Order = order, .Value = blob},
  };
  CHECK_THROWS_WITH(
      smolqlite::Chunk::Of(rows),
      std::format(
          "cannot encode a chunk: row 2 has order {}, not above row 1's 7",
          order));
}

TEST_CASE("Chunk::Of counts the header and entries toward its size limit") {
  using smolqlite::Chunk;
  // Reuse one payload so testing the limit needs only a small input buffer.
  constexpr std::size_t kCount = 1024;
  const smolqlite::ByteBuffer payload(Chunk::kMaxDecodedBytes / kCount);
  std::array<Chunk::OrderedRow, kCount> rows{};
  std::int64_t order = 0;
  for (auto& row : rows) {
    row = {.Order = order++, .Value = std::span<const std::byte>{payload}};
  }
  CHECK_THROWS_WITH(
      Chunk::Of(rows),
      std::format("cannot encode a chunk: it decodes to {} bytes, over the {} "
                  "byte limit",
                  Chunk::DecodedBytes(kCount, Chunk::kMaxDecodedBytes),
                  Chunk::kMaxDecodedBytes));
}

TEST_CASE("Chunk::Decompress rejects a decoder that returns a short result") {
  constexpr std::size_t kFrameSize = 32;
  struct ShortDecoder {
    static auto DecompressedSize(std::span<const std::byte> /*frame*/)
        -> std::size_t {
      return kFrameSize;
    }
    static auto Decompress(std::span<const std::byte> /*frame*/,
                           std::span<std::byte> dst) -> std::span<std::byte> {
      return dst.first(kFrameSize - 1);
    }
  } decoder;
  constexpr std::array kStored = {std::byte{smolqlite::Chunk::kFormat}};
  CHECK_THROWS_WITH(
      smolqlite::Chunk::Decompress(kStored, decoder),
      std::format("it decoded to {} bytes, not the {} its frame records",
                  kFrameSize - 1, kFrameSize));
}
