#include <catch2/catch_amalgamated.hpp>

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "smolqlite/buffer.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"

namespace {

constexpr int kSamples = 64;
constexpr std::size_t kDictionaryBytes = 4096;

struct CountingSource {
  smolqlite::ZstdDictionary Dictionary;
  int& Loads;

  [[nodiscard]] auto Load() const -> std::optional<smolqlite::ZstdDictionary> {
    ++Loads;
    return Dictionary;
  }
};

[[nodiscard]] auto Sample(int index) -> smolqlite::ByteBuffer {
  const auto text = std::format(
      "{{\"type\": \"tool_result\", \"tool\": \"bash\", \"session\": {}, "
      "\"output\": \"exit code {}\", \"cwd\": \"/home/agent/repository\"}}",
      index, index % 3);
  return std::as_bytes(std::span{text}) |
         std::ranges::to<smolqlite::ByteBuffer>();
}

[[nodiscard]] auto Trained() -> smolqlite::ZstdDictionary {
  smolqlite::ZstdTrainer trainer;
  std::ranges::for_each(std::views::iota(0, kSamples),
                        [&](int index) -> void { trainer.Add(Sample(index)); });

  auto dictionary = trainer.Train(kDictionaryBytes);
  if (!dictionary) {
    throw std::runtime_error{"zstd trained no dictionary on the samples"};
  }

  return *std::move(dictionary);
}

[[nodiscard]] auto Compressed(smolqlite::ZstdCompressor& zstd,
                              std::span<const std::byte> src)
    -> smolqlite::ByteBuffer {
  smolqlite::ByteBuffer frame(zstd.CompressBound(src.size()));
  frame.resize(zstd.Compress(src, frame).size());
  return frame;
}

[[nodiscard]] auto Decompressed(auto& zstd, std::span<const std::byte> frame)
    -> smolqlite::ByteBuffer {
  smolqlite::ByteBuffer decoded(zstd.DecompressedSize(frame));
  decoded.resize(zstd.Decompress(frame, decoded).size());
  return decoded;
}

}  // namespace

TEST_CASE("a decoder loads one dictionary lazily across mixed frames") {
  const auto dictionary = Trained();
  const auto sample = Sample(kSamples);

  smolqlite::ZstdCompressor writer;
  const auto plain = Compressed(writer, sample);

  writer.CompressWith(dictionary);
  const auto frame = Compressed(writer, sample);
  REQUIRE(frame.size() < plain.size());

  int loads = 0;
  smolqlite::ZstdDecoder reader{
      CountingSource{.Dictionary = dictionary, .Loads = loads}};

  CHECK(Decompressed(reader, plain) == sample);
  CHECK(loads == 0);

  CHECK(Decompressed(reader, frame) == sample);
  CHECK(Decompressed(reader, plain) == sample);
  CHECK(Decompressed(reader, frame) == sample);
  CHECK(loads == 1);

  reader.ClearDictionary();
  CHECK(Decompressed(reader, frame) == sample);
  CHECK(loads == 2);
}

TEST_CASE("a frame requires its own dictionary") {
  const auto dictionary = Trained();

  smolqlite::ZstdCompressor writer;
  writer.CompressWith(dictionary);
  const auto frame = Compressed(writer, Sample(kSamples));

  smolqlite::ZstdDecoder plain;
  CHECK_THROWS_AS(Decompressed(plain, frame), smolqlite::ZstdError);

  auto bytes = dictionary.Bytes() | std::ranges::to<smolqlite::ByteBuffer>();
  // The dictionary id follows zstd's four-byte magic number.
  bytes[4] ^= std::byte{1};

  int loads = 0;
  smolqlite::ZstdDecoder other{CountingSource{
      .Dictionary = smolqlite::ZstdDictionary{std::move(bytes)},
      .Loads = loads,
  }};
  CHECK_THROWS_AS(Decompressed(other, frame), smolqlite::ZstdError);
  CHECK(loads == 1);
}

TEST_CASE("malformed dictionary headers are rejected") {
  CHECK_THROWS_AS(static_cast<void>(smolqlite::ZstdDictionary{Sample(0)}),
                  smolqlite::ZstdError);

  const auto dictionary = Trained();
  const auto truncated = dictionary.Bytes().first(8);
  CHECK_THROWS_AS(static_cast<void>(smolqlite::ZstdDictionary{
                      std::ranges::to<smolqlite::ByteBuffer>(truncated)}),
                  smolqlite::ZstdError);
}

TEST_CASE("insufficient samples yield no dictionary") {
  smolqlite::ZstdTrainer trainer;
  trainer.Add(Sample(0));
  CHECK_FALSE(trainer.Train(kDictionaryBytes));
}
