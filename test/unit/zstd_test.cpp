#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "smolqlite/buffer.hpp"
#include "smolqlite/compressors/zstd.hpp"

namespace {

using smolqlite::ByteBuffer;
using smolqlite::ZstdCompressor;
using smolqlite::ZstdDictionary;

constexpr int kSamples = 64;
constexpr std::size_t kDictionaryBytes = 4096;

[[nodiscard]] auto Sample(int index) -> ByteBuffer {
  const auto text = std::format(
      "{{\"type\": \"tool_result\", \"tool\": \"bash\", \"session\": {}, "
      "\"output\": \"exit code {}\", \"cwd\": \"/home/agent/repository\"}}",
      index, index % 3);
  return std::as_bytes(std::span{text}) | std::ranges::to<ByteBuffer>();
}

[[nodiscard]] auto Trained() -> ZstdDictionary {
  const auto samples = std::views::iota(0, kSamples) |
                       std::views::transform(Sample) |
                       std::ranges::to<std::vector>();
  const auto spans =
      samples |
      std::views::transform(
          [](const ByteBuffer& sample) -> std::span<const std::byte> {
            return sample;
          }) |
      std::ranges::to<std::vector>();
  auto dictionary = ZstdDictionary::Train(spans, kDictionaryBytes);
  if (!dictionary) {
    throw std::runtime_error{"zstd trained no dictionary on the samples"};
  }

  return *std::move(dictionary);
}

[[nodiscard]] auto Compressed(ZstdCompressor& zstd,
                              std::span<const std::byte> src) -> ByteBuffer {
  ByteBuffer frame(zstd.CompressBound(src.size()));
  frame.resize(zstd.Compress(src, frame).size());
  return frame;
}

[[nodiscard]] auto Decompressed(ZstdCompressor& zstd,
                                std::span<const std::byte> frame)
    -> ByteBuffer {
  ByteBuffer decoded(zstd.DecompressedSize(frame));
  decoded.resize(zstd.Decompress(frame, decoded).size());
  return decoded;
}

}  // namespace

TEST_CASE("a frame compressed with a dictionary decompresses through it") {
  const auto dictionary = Trained();
  const auto sample = Sample(kSamples);
  ZstdCompressor plain;
  ZstdCompressor with_dictionary;
  with_dictionary.LoadDictionary(dictionary);
  const auto frame = Compressed(with_dictionary, sample);
  REQUIRE(frame.size() < Compressed(plain, sample).size());

  ZstdCompressor reader{[&dictionary](std::uint32_t dictionaryId)
                            -> std::optional<ZstdDictionary> {
    if (dictionaryId != dictionary.Id()) {
      return std::nullopt;
    }

    return ZstdDictionary{dictionary.Bytes() | std::ranges::to<ByteBuffer>()};
  }};
  CHECK(Decompressed(reader, frame) == sample);
  CHECK(Decompressed(with_dictionary, frame) == sample);
}

TEST_CASE("a frame naming a missing dictionary does not decompress") {
  const auto dictionary = Trained();
  ZstdCompressor with_dictionary;
  with_dictionary.LoadDictionary(dictionary);
  const auto frame = Compressed(with_dictionary, Sample(kSamples));

  ZstdCompressor without{
      [](std::uint32_t /*dictionaryId*/) -> std::optional<ZstdDictionary> {
        return std::nullopt;
      }};
  CHECK_THROWS_AS(Decompressed(without, frame), smolqlite::ZstdError);
  ZstdCompressor plain;
  CHECK_THROWS_AS(Decompressed(plain, frame), smolqlite::ZstdError);
}

TEST_CASE("bytes that are not a zstd dictionary are refused") {
  CHECK_THROWS_AS(static_cast<void>(ZstdDictionary{Sample(0)}),
                  smolqlite::ZstdError);
}

TEST_CASE("training on no samples yields no dictionary") {
  CHECK_FALSE(ZstdDictionary::Train({}, kDictionaryBytes).has_value());
}
