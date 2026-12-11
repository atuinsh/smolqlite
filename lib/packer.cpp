#include "packer.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "algos.hpp"
#include "buffer.hpp"
#include "chunk.hpp"
#include "chunk_cache.hpp"
#include "compressors/zstd.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "tables/chunks.hpp"
#include "tables/dead.hpp"
#include "tables/dictionaries.hpp"
#include "tables/merged.hpp"

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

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
  sqlextpp::StorageClass Type;
  std::span<const std::byte> Bytes;

  [[nodiscard]] static auto From(std::span<const tables::Chunks::Range> packed,
                                 const tables::Merged::InlineRow& row)
      -> std::optional<Candidate> {
    const auto gap = GapAt(packed, row.Order);
    if (!gap || !row.Bytes) {
      return std::nullopt;
    }

    return Candidate{
        .Order = row.Order,
        .Gap = *gap,
        .Type = row.Type,
        .Bytes = *row.Bytes,
    };
  }
};

class PendingChunk {
 public:
  [[nodiscard]] PendingChunk(std::size_t targetBytes,
                             sqlextpp::TextEncoding encoding)
      : target_bytes_(targetBytes), encoding_(encoding) {}

  [[nodiscard]] auto Empty() const noexcept -> bool { return rows_.empty(); }

  [[nodiscard]] auto Accepts(const Candidate& row) const -> bool {
    const std::size_t size =
        Chunk::DecodedBytes(rows_.size() + 1, bytes_.size() + row.Bytes.size());
    return Empty() ? size <= Chunk::kMaxDecodedBytes
                   : row.Gap == gap_ && size <= target_bytes_;
  }

  void Append(const Candidate& row) {
    gap_ = row.Gap;
    rows_.push_back({
        .Order = row.Order,
        .Type = row.Type,
        .Offset = bytes_.size(),
        .Size = row.Bytes.size(),
    });
    bytes_.append_range(row.Bytes);
  }

  [[nodiscard]] auto Rows() const -> std::vector<Chunk::OrderedRow> {
    return rows_ |
           std::views::transform([this](const Slot& row) -> Chunk::OrderedRow {
             return {
                 .Order = row.Order,
                 .Value =
                     Chunk::Row{row.Type,
                                std::span{bytes_}.subspan(row.Offset, row.Size),
                                encoding_},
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
  sqlextpp::TextEncoding encoding_;
  std::ptrdiff_t gap_ = 0;
  std::vector<Slot> rows_;
  std::vector<std::byte> bytes_;
};

}  // namespace

Packer::Packer(tables::Merged merged, tables::Chunks chunks, tables::Dead dead,
               tables::Dictionaries dictionaries, ChunkCache& cache,
               const Options& options)
    : merged_(std::move(merged)),
      chunks_(chunks),
      dead_(dead),
      dictionaries_(dictionaries),
      cache_(cache),
      chunk_size_bytes_(options.ChunkSizeBytes),
      deadline_(options.Deadline),
      encoding_(options.Encoding),
      zstd_(options.Level) {}

auto Packer::PackIdleGroups(const sqlextpp::AnyValue& counter) -> Pass {
  return std::ranges::all_of(merged_.IdleGroups(counter),
                             std::bind_front(&Packer::PackGroup, this))
             ? Pass::kFinished
             : Pass::kOutOfTime;
}

auto Packer::PackGroup(const sqlextpp::AnyValue& group) -> bool {
  const auto packed = chunks_.Ranges(group);
  auto rows = merged_.InlineRows(group);
  auto candidates = rows | std::views::transform(std::bind_front(
                               Candidate::From, std::span{packed}));

  return std::ranges::all_of(
      Batched(candidates, PendingChunk{chunk_size_bytes_, encoding_}),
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
  auto chunk = Chunk::Of(rows);
  const auto data = chunk.Encode(zstd_);
  const auto chunk_id = chunks_.Insert({
      .Group = group,
      .Orders = orders,
      .Tier = kFirstTier,
      .Data = data,
  });
  cache_.Remember(chunk_id, std::move(chunk));
  merged_.MarkPacked(group, orders);
  dead_.Forget(group, orders);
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
