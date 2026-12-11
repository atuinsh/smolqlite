#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fuzz/connection.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/compressors/zstd.hpp"

namespace {

constexpr int kMaxRows = 64;
constexpr std::size_t kMaxRowBytes = 512;
constexpr int kMaxLevel = 22;
constexpr std::size_t kDictionaryBytes = 4096;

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

  std::vector<smolqlite::Chunk::OrderedRow> rows;
  rows.reserve(model.size());
  for (const auto& [order, stored] : model) {
    rows.push_back({
        .Order = order,
        .Value = stored.IsText
                     ? smolqlite::Chunk::Row{std::string_view{
                           reinterpret_cast<const char*>(stored.Bytes.data()),
                           stored.Bytes.size()}}
                     : smolqlite::Chunk::Row{std::span{stored.Bytes}},
    });
  }

  smolqlite::ZstdCompressor zstd{fdp.ConsumeIntegralInRange(1, kMaxLevel)};
  if (fdp.ConsumeBool()) {
    const auto samples =
        model | std::views::values |
        std::views::transform(
            [](const Stored& stored) -> std::span<const std::byte> {
              return stored.Bytes;
            }) |
        std::ranges::to<std::vector>();
    if (const auto dictionary =
            smolqlite::ZstdDictionary::Train(samples, kDictionaryBytes)) {
      zstd.LoadDictionary(*dictionary);
    }
  }
  smolqlite::ByteBuffer encoded;
  try {
    encoded = smolqlite::Chunk::Encode(rows, zstd);
  } catch (const smolqlite::UnencodableChunk&) {
    if (!rows.empty()) {
      Violation("every non-empty chunk encodes",
                std::format("{} rows", rows.size()));
    }

    return 0;
  }

  const auto chunk = smolqlite::Chunk::Decode(encoded, zstd);
  for (const auto& [order, stored] : model) {
    const auto row = chunk.Find(order);
    if (!row ||
        (row->Class() == sqlextpp::StorageClass::kText) != stored.IsText ||
        !std::ranges::equal(row->Bytes(), stored.Bytes)) {
      Violation("a chunk returns every row it encoded",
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
