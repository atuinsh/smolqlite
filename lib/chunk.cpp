#include "chunk.hpp"

#include <sqlite3ext.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "compressors/zstd.hpp"

namespace smolqlite {

namespace {

static_assert(std::endian::native == std::endian::little);

struct Header {
  std::uint32_t Count;
  std::uint32_t Reserved;
};

struct Entry {
  std::int64_t Ord;
  std::uint32_t Offset;
  std::uint32_t LengthAndFlags;
};

constexpr std::size_t kHeaderBytes = 8;
constexpr std::size_t kEntryBytes = 16;
static_assert(sizeof(Header) == kHeaderBytes);
static_assert(sizeof(Entry) == kEntryBytes);

enum class Type : std::uint8_t { kInteger, kReal, kText, kBlob };

static_assert(std::to_underlying(Type::kInteger) == SQLITE_INTEGER - 1);
static_assert(std::to_underlying(Type::kReal) == SQLITE_FLOAT - 1);
static_assert(std::to_underlying(Type::kText) == SQLITE_TEXT - 1);
static_assert(std::to_underlying(Type::kBlob) == SQLITE_BLOB - 1);

constexpr unsigned kTypeShift = 26;
constexpr unsigned kTypeBits = 2;
constexpr std::uint32_t kLengthMask = (std::uint32_t{1} << kTypeShift) - 1;
constexpr std::uint32_t kTypeMask = (std::uint32_t{1} << kTypeBits) - 1;
constexpr std::uint32_t kReservedMask =
    ~((std::uint32_t{1} << (kTypeShift + kTypeBits)) - 1);

constexpr int kDecompressOnlyLevel = 1;

template <typename T>
[[nodiscard]] auto Load(std::span<const std::byte> bytes) noexcept -> T {
  T value{};
  std::memcpy(&value, bytes.data(), sizeof(T));
  return value;
}

[[nodiscard]] auto EntriesOf(std::span<const std::byte> decoded,
                             std::size_t count) noexcept
    -> std::span<const std::byte> {
  return decoded.subspan(sizeof(Header), count * sizeof(Entry));
}

[[nodiscard]] auto RowsOf(std::span<const std::byte> decoded,
                          std::size_t count) noexcept
    -> std::span<const std::byte> {
  return decoded.subspan(sizeof(Header) + (count * sizeof(Entry)));
}

[[nodiscard]] auto EntryAt(std::span<const std::byte> entries,
                           std::size_t index) noexcept -> Entry {
  return Load<Entry>(entries.subspan(index * sizeof(Entry), sizeof(Entry)));
}

[[nodiscard]] constexpr auto TypeOf(const Entry& entry) noexcept -> Type {
  return static_cast<Type>((entry.LengthAndFlags >> kTypeShift) & kTypeMask);
}

[[nodiscard]] constexpr auto LengthOf(const Entry& entry) noexcept
    -> std::uint32_t {
  return entry.LengthAndFlags & kLengthMask;
}

[[nodiscard]] auto Decompress(std::span<const std::byte> frame)
    -> std::vector<std::byte> {
  try {
    ZstdCompressor zstd{kDecompressOnlyLevel};
    const std::size_t size = zstd.DecompressedSize(frame);
    if (size > Chunk::kMaxDecodedBytes) {
      throw CorruptChunk{
          std::format("it decodes to {} bytes, over the {} byte limit", size,
                      Chunk::kMaxDecodedBytes)};
    }

    std::vector<std::byte> decoded(size);
    if (const auto written = zstd.Decompress(frame, decoded).size();
        written != size) {
      throw CorruptChunk{
          std::format("it decoded to {} bytes, not the {} its frame records",
                      written, size)};
    }

    return decoded;
  } catch (const ZstdError& err) {
    throw CorruptChunk{err.what()};
  }
}

[[nodiscard]] auto CheckHeader(std::span<const std::byte> decoded)
    -> std::size_t {
  if (decoded.size() < sizeof(Header)) {
    throw CorruptChunk{std::format(
        "it decodes to {} bytes, too few for its header", decoded.size())};
  }

  const auto header = Load<Header>(decoded);
  if (header.Reserved != 0) {
    throw CorruptChunk{
        std::format("its header's reserved field is {}", header.Reserved)};
  }

  if (header.Count == 0) {
    throw CorruptChunk{"it holds no rows"};
  }

  const std::size_t capacity =
      (decoded.size() - sizeof(Header)) / sizeof(Entry);
  if (header.Count > capacity) {
    throw CorruptChunk{
        std::format("it claims {} rows, but has room for {} entries",
                    header.Count, capacity)};
  }

  return header.Count;
}

void CheckEntries(std::span<const std::byte> entries,
                  std::span<const std::byte> rows) {
  for (const auto index :
       std::views::iota(0UZ, entries.size() / sizeof(Entry))) {
    const Entry entry = EntryAt(entries, index);
    if ((entry.LengthAndFlags & kReservedMask) != 0) {
      throw CorruptChunk{std::format("entry {} sets reserved bits", index)};
    }

    if (const Type type = TypeOf(entry);
        type != Type::kText && type != Type::kBlob) {
      throw CorruptChunk{
          std::format("entry {} has type {}, which format {} does not pack",
                      index, std::to_underlying(type), Chunk::kFormat)};
    }

    if (std::uint64_t{entry.Offset} + LengthOf(entry) > rows.size()) {
      throw CorruptChunk{
          std::format("entry {} ends past the chunk's {} bytes of rows", index,
                      rows.size())};
    }

    if (index == 0) {
      continue;
    }

    if (const Entry previous = EntryAt(entries, index - 1);
        entry.Ord <= previous.Ord) {
      throw CorruptChunk{
          std::format("entry {} has order {}, not above entry {}'s {}", index,
                      entry.Ord, index - 1, previous.Ord)};
    }
  }
}

}  // namespace

CorruptChunk::CorruptChunk(std::string_view reason)
    : sqlextpp::exception::Base(std::string{reason}) {}

CorruptChunk::CorruptChunk(std::int64_t config, std::int64_t chunk,
                           const CorruptChunk& cause)
    : sqlextpp::exception::Base(
          std::format("chunk {} of _smolqlite_{}_chunks is corrupt: {}", chunk,
                      config, cause.what())) {}

Chunk::Chunk(std::vector<std::byte> decoded, std::size_t count) noexcept
    : decoded_(std::move(decoded)), count_(count) {}

auto Chunk::Decode(std::span<const std::byte> stored) -> Chunk {
  if (stored.empty()) {
    throw CorruptChunk{"it is empty"};
  }

  if (const auto format = std::to_integer<std::uint8_t>(stored.front());
      format != kFormat) {
    throw CorruptChunk{
        std::format("its format is {}, not {}", format, kFormat)};
  }

  auto decoded = Decompress(stored.subspan(1));
  const std::size_t count = CheckHeader(decoded);
  CheckEntries(EntriesOf(decoded, count), RowsOf(decoded, count));

  return Chunk{std::move(decoded), count};
}

auto Chunk::Find(std::int64_t ord) const -> std::optional<Row> {
  const auto entries = EntriesOf(decoded_, count_);
  const auto indices = std::views::iota(0UZ, count_);
  const auto found = std::ranges::lower_bound(
      indices, ord, {}, [entries](std::size_t index) -> std::int64_t {
        return EntryAt(entries, index).Ord;
      });
  if (found == indices.end()) {
    return std::nullopt;
  }

  const Entry entry = EntryAt(entries, *found);
  if (entry.Ord != ord) {
    return std::nullopt;
  }

  const auto bytes =
      RowsOf(decoded_, count_).subspan(entry.Offset, LengthOf(entry));
  if (TypeOf(entry) == Type::kText) {
    return std::string_view{reinterpret_cast<const char*>(bytes.data()),
                            bytes.size()};
  }

  return bytes;
}

}  // namespace smolqlite
