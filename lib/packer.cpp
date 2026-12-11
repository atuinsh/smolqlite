#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "algos.hpp"
#include "buffer.hpp"
#include "chunk.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "tables/tables.hpp"

namespace smolqlite {

namespace {

constexpr std::int64_t kFirstTier = 0;
constexpr std::size_t kDictionaryBytes = 112UZ * 1024;
constexpr std::size_t kStoredBytesBeforeTraining = 1024UZ * 1024;
constexpr std::size_t kSampleBytes = 4UZ * 1024 * 1024;

[[nodiscard]] auto NewestChunks(const tables::Chunks& chunks,
                                ZstdCompressor& zstd, std::size_t budgetBytes)
    -> std::vector<ByteBuffer> {
  std::vector<ByteBuffer> decoded;
  std::size_t bytes = 0;
  for (const auto stored : chunks.Newest()) {
    if (bytes >= budgetBytes) {
      break;
    }

    const auto chunk = Chunk::Decompress(stored, zstd);
    const auto kept =
        std::span{chunk}.first(std::min(chunk.size(), budgetBytes - bytes));
    bytes += kept.size();
    decoded.emplace_back(kept.begin(), kept.end());
  }

  return decoded;
}

[[nodiscard]] auto GapAt(std::span<const tables::Chunks::Range> packed,
                         std::int64_t order) -> std::optional<std::ptrdiff_t> {
  const auto next = std::ranges::upper_bound(packed, order, {},
                                             &tables::Chunks::Range::First);
  if (next != packed.begin() && std::prev(next)->Last >= order) {
    return std::nullopt;
  }

  return next - packed.begin();
}

struct Candidate {
  std::int64_t Order;
  std::ptrdiff_t Gap;
  Chunk::Row Value;

  [[nodiscard]] static auto From(std::span<const tables::Chunks::Range> packed,
                                 const tables::Merged::InlineRow& row)
      -> std::optional<Candidate> {
    const auto gap = GapAt(packed, row.Order);
    const auto value = row.Value.and_then(Chunk::Row::FromValue);
    if (!gap || !value) {
      return std::nullopt;
    }

    return Candidate{.Order = row.Order, .Gap = *gap, .Value = *value};
  }
};

class PendingChunk {
 public:
  [[nodiscard]] explicit PendingChunk(std::size_t targetBytes)
      : target_bytes_(targetBytes) {}

  [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

  [[nodiscard]] auto Accepts(const Candidate& row) const -> bool {
    const std::size_t size = Chunk::DecodedBytes(
        rows_.size() + 1, bytes_.size() + row.Value.Bytes().size());
    return Empty() ? size <= Chunk::kMaxDecodedBytes
                   : row.Gap == gap_ && size <= target_bytes_;
  }

  void Append(const Candidate& row) {
    const auto bytes = row.Value.Bytes();
    gap_ = row.Gap;
    rows_.push_back({
        .Order = row.Order,
        .Type = row.Value.Class(),
        .Offset = bytes_.size(),
        .Size = bytes.size(),
    });
    bytes_.append_range(bytes);
  }

  [[nodiscard]] auto Rows() const -> std::vector<Chunk::OrderedRow> {
    return rows_ |
           std::views::transform([this](const Slot& row) -> Chunk::OrderedRow {
             return {
                 .Order = row.Order,
                 .Value = Chunk::Row{row.Type, std::span{bytes_}.subspan(
                                                   row.Offset, row.Size)},
             };
           }) |
           std::ranges::to<std::vector>();
  }

 private:
  struct Slot {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::size_t Offset;
    std::size_t Size;
  };

  std::size_t target_bytes_;
  std::ptrdiff_t gap_ = 0;
  std::vector<Slot> rows_;
  std::vector<std::byte> bytes_;
};

}  // namespace

Packer::Packer(tables::Merged merged, tables::Chunks chunks,
               tables::Dictionaries dictionaries, const Options& options)
    : merged_(std::move(merged)),
      chunks_(chunks),
      dictionaries_(dictionaries),
      chunk_size_bytes_(options.ChunkSizeBytes),
      deadline_(options.Deadline),
      zstd_(options.Level) {}

void Packer::PackIdleGroups(const sqlextpp::AnyValue& counter) {
  for (const auto& group : merged_.IdleGroups(counter)) {
    if (!PackGroup(group)) {
      return;
    }
  }
}

auto Packer::PackGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto packed = chunks_.Ranges(group);
  auto rows = merged_.InlineRows(group);
  auto candidates = rows | std::views::transform(std::bind_front(
                               Candidate::From, std::span{packed}));

  return std::ranges::all_of(
      Batched(candidates, PendingChunk{chunk_size_bytes_}),
      [&](const PendingChunk& chunk) -> bool {
        Write(group, chunk.Rows());
        return std::chrono::steady_clock::now() < deadline_;
      });
}

void Packer::Write(const sqlextpp::AnyValue& group,
                   std::span<const Chunk::OrderedRow> rows) {
  const tables::Chunks::Range orders = {
      .First = rows.front().Order,
      .Last = rows.back().Order,
  };
  const auto training = training_.has_value() ? *training_ : Load();
  const auto data = Chunk::Encode(rows, zstd_);
  chunks_.Insert({
      .Group = group,
      .Orders = orders,
      .Tier = kFirstTier,
      .Data = data,
  });
  merged_.MarkPacked(group, orders);
  training_ = Wrote(training, data.size());
}

auto Packer::Load() -> Training {
  dictionaries_.Create();
  auto trained = dictionaries_.Trained();
  if (!trained) {
    return Counting{static_cast<std::size_t>(chunks_.StoredBytes())};
  }

  zstd_.LoadDictionary(ZstdDictionary{*std::move(trained)});
  return Settled{};
}

auto Packer::Wrote(Training training, std::size_t storedBytes) -> Training {
  return std::visit(Overloaded{
                        [](Settled settled) -> Training { return settled; },
                        [this, storedBytes](Counting counting) -> Training {
                          const std::size_t stored =
                              counting.StoredBytes + storedBytes;
                          if (stored < kStoredBytesBeforeTraining) {
                            return Counting{stored};
                          }

                          Train();
                          return Settled{};
                        },
                    },
                    training);
}

void Packer::Train() {
  const auto samples = NewestChunks(chunks_, zstd_, kSampleBytes);
  const auto spans =
      samples |
      std::views::transform(
          [](const ByteBuffer& sample) -> std::span<const std::byte> {
            return sample;
          }) |
      std::ranges::to<std::vector>();
  if (const auto dictionary = ZstdDictionary::Train(spans, kDictionaryBytes)) {
    dictionaries_.Insert(dictionary->Id(), dictionary->Bytes());
    zstd_.LoadDictionary(*dictionary);
  }
}

}  // namespace smolqlite
