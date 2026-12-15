#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "fuzz/connection.hpp"
#include "smolqlite/buffer.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/sql3/string.hpp"

namespace {

constexpr int kMaxRows = 64;
constexpr std::size_t kMaxRowBytes = 512;
constexpr int kMaxLevel = 22;
constexpr std::size_t kDictionaryBytes = 4096;

struct FrameDictionary {
  std::optional<smolqlite::ZstdDictionary> Dictionary;

  [[nodiscard]] auto Load() const -> std::optional<smolqlite::ZstdDictionary> {
    return Dictionary;
  }
};

struct Stored {
  bool IsText;
  std::vector<std::byte> Bytes;
};

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  using smolqlite::fuzz::Violation;

  FuzzedDataProvider fdp{data, size};
  std::map<std::int64_t, Stored> model;
  const int count = fdp.ConsumeIntegralInRange(0, kMaxRows);
  for (int row = 0; row < count && fdp.remaining_bytes() > 0; ++row) {
    const auto order = fdp.ConsumeIntegral<std::int64_t>();
    const bool is_text = fdp.ConsumeBool();
    model.insert_or_assign(
        order,
        Stored{
            .IsText = is_text,
            .Bytes = fdp.ConsumeBytes<std::byte>(
                fdp.ConsumeIntegralInRange<std::size_t>(0, kMaxRowBytes)),
        });
  }

  const auto encoding = fdp.PickValueInArray(std::array{
      sqlextpp::TextEncoding::kUtf8,
      sqlextpp::TextEncoding::kUtf16le,
      sqlextpp::TextEncoding::kUtf16be,
  });
  std::vector<smolqlite::Chunk::OrderedRow> rows;
  rows.reserve(model.size());
  for (const auto& [order, stored] : model) {
    rows.push_back({
        .Order = order,
        .Value =
            smolqlite::Chunk::Row{stored.IsText ? sqlextpp::StorageClass::kText
                                                : sqlextpp::StorageClass::kBlob,
                                  std::span{stored.Bytes}, encoding},
    });
  }

  smolqlite::ZstdCompressor zstd{fdp.ConsumeIntegralInRange(1, kMaxLevel)};
  std::optional<smolqlite::ZstdDictionary> dictionary;
  if (fdp.ConsumeBool()) {
    smolqlite::ZstdTrainer trainer;
    std::ranges::for_each(
        model | std::views::values,
        [&](const Stored& stored) -> void { trainer.Add(stored.Bytes); });

    dictionary = trainer.Train(kDictionaryBytes);
    if (dictionary) {
      zstd.CompressWith(*dictionary);
    }
  }

  smolqlite::ByteBuffer encoded;
  try {
    encoded = smolqlite::Chunk::Of(rows).Encode(zstd);
  } catch (const smolqlite::UnencodableChunk&) {
    if (!rows.empty()) {
      Violation("every non-empty chunk encodes",
                std::format("{} rows", rows.size()));
    }

    return 0;
  }

  smolqlite::ZstdDecoder reader{
      FrameDictionary{.Dictionary = std::move(dictionary)}};
  const auto chunk = smolqlite::Chunk::Decode(encoded, reader);

  for (const auto& [order, stored] : model) {
    const auto row = chunk.Find(order);
    if (!row ||
        (row->Class() == sqlextpp::StorageClass::kText) != stored.IsText ||
        !std::ranges::equal(row->Bytes(), stored.Bytes)) {
      Violation("a chunk returns every row it encoded",
                std::format("order {}", order));
    }

    if (const auto* const text = std::get_if<sqlextpp::EncodedTextView>(&*row);
        text != nullptr && text->Encoding != encoding) {
      Violation("a chunk keeps the text encoding it was encoded with",
                std::format("order {}", order));
    }
  }

  const auto probe = fdp.ConsumeIntegral<std::int64_t>();
  if (chunk.Find(probe).has_value() != model.contains(probe)) {
    Violation("a chunk finds only the orders it encoded",
              std::format("order {}", probe));
  }

  return 0;
}
