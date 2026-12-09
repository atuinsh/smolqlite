#include "chunk.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "algos.hpp"
#include "compressors/zstd.hpp"

namespace smolqlite {

namespace {

constexpr int kDecompressOnlyLevel = 1;

[[nodiscard]] auto Decompress(std::span<const std::byte> frame)
    -> std::vector<std::byte> {
  try {
    ZstdCompressor zstd{kDecompressOnlyLevel};
    const std::size_t size = zstd.DecompressedSize(frame);
    if (size > Chunk::kMaxDecodedBytes) {
      throw OversizedChunk{size};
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

[[nodiscard]] auto RowBytes(const Chunk::Row& row)
    -> std::span<const std::byte> {
  return std::visit(
      Overloaded{
          [](std::string_view text) -> std::span<const std::byte> {
            return std::as_bytes(std::span{text});
          },
          [](std::span<const std::byte> blob) -> std::span<const std::byte> {
            return blob;
          },
      },
      row);
}

}  // namespace

Chunk::Chunk(std::vector<std::byte> decoded, const Header& header)
    : decoded_(std::move(decoded)), entries_([&] -> std::vector<Entry> {
        const std::size_t count = header.EntryCount();
        const std::span<const std::byte> table =
            std::span{decoded_}.subspan(Header::kBytes, count * Entry::kBytes);
        const std::span<const std::byte> rows =
            std::span{decoded_}.subspan(Header::kBytes + table.size());

        return std::views::zip_transform(
                   [&](std::size_t index,
                       std::span<const std::byte> record) -> Entry {
                     return Entry{record.first<Entry::kBytes>(), rows, index};
                   },
                   std::views::iota(0UZ, count), Slices(table, Entry::kBytes)) |
               std::ranges::to<std::vector>();
      }()) {
  if (const auto unordered = std::ranges::adjacent_find(
          entries_, std::ranges::greater_equal{}, &Entry::Order);
      unordered != entries_.end()) {
    const auto index = static_cast<std::size_t>(unordered - entries_.begin());
    throw CorruptChunk{
        std::format("entry {} has order {}, not above entry {}'s {}", index + 1,
                    std::next(unordered)->Order(), index, unordered->Order())};
  }
}

Chunk::Header::Header(std::span<const std::byte> decoded) {
  if (decoded.size() < kBytes) {
    throw CorruptChunk{std::format(
        "it decodes to {} bytes, too few for its header", decoded.size())};
  }

  const Layout layout{decoded.first<kBytes>()};
  if (const auto reserved = layout.Get<Reserved>(); reserved != 0) {
    throw CorruptChunk{
        std::format("its header's reserved field is {}", reserved)};
  }

  const std::uint32_t count = layout.Get<Count>();
  if (count == 0) {
    throw CorruptChunk{"it holds no rows"};
  }

  const std::size_t capacity = (decoded.size() - kBytes) / Entry::kBytes;
  if (count > capacity) {
    throw CorruptChunk{std::format(
        "it claims {} rows, but has room for {} entries", count, capacity)};
  }

  entry_count_ = count;
}

auto Chunk::Header::Encode(std::uint32_t count)
    -> std::array<std::byte, kBytes> {
  return Layout{count, 0}.Bytes();
}

Chunk::Entry::Entry(std::span<const std::byte, kBytes> record,
                    std::span<const std::byte> rows, std::size_t index) {
  const Layout layout{record};
  order_ = layout.Get<Ord>();

  const auto flags = layout.Get<LengthAndFlags>();
  if (flags.Get<Reserved>() != 0) {
    throw CorruptChunk{std::format("entry {} sets reserved bits", index)};
  }

  const sqlextpp::StorageClass type = flags.Get<Type>();
  if (type != sqlextpp::StorageClass::kText &&
      type != sqlextpp::StorageClass::kBlob) {
    throw CorruptChunk{
        std::format("entry {} has type {}, which format {} does not pack",
                    index, std::to_underlying(type), Chunk::kFormat)};
  }

  const std::uint32_t offset = layout.Get<Offset>();
  const std::uint32_t length = flags.Get<Length>();
  if (std::uint64_t{offset} + length > rows.size()) {
    throw CorruptChunk{std::format(
        "entry {} ends past the chunk's {} bytes of rows", index, rows.size())};
  }

  const auto bytes = rows.subspan(offset, length);
  value_ = type == sqlextpp::StorageClass::kText
               ? Row{std::string_view{
                     reinterpret_cast<const char*>(bytes.data()), bytes.size()}}
               : Row{bytes};
}

auto Chunk::Entry::Encode(std::int64_t order, std::uint32_t offset,
                          const Row& value) -> std::array<std::byte, kBytes> {
  const sqlextpp::StorageClass type =
      std::holds_alternative<std::string_view>(value)
          ? sqlextpp::StorageClass::kText
          : sqlextpp::StorageClass::kBlob;
  const auto length = static_cast<std::uint32_t>(RowBytes(value).size());
  return Layout{order, offset, LengthAndFlags::WireType{length, type, 0}}
      .Bytes();
}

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
  const Header header{decoded};
  return Chunk{std::move(decoded), header};
}

auto Chunk::Encode(std::span<const OrderedRow> rows, int level)
    -> std::vector<std::byte> {
  if (rows.empty()) {
    throw UnencodableChunk{"it holds no rows"};
  }

  if (const auto unordered = std::ranges::adjacent_find(
          rows, std::ranges::greater_equal{}, &OrderedRow::Order);
      unordered != rows.end()) {
    const auto index = static_cast<std::size_t>(unordered - rows.begin());
    throw UnencodableChunk{
        std::format("row {} has order {}, not above row {}'s {}", index + 1,
                    std::next(unordered)->Order, index, unordered->Order)};
  }

  const std::size_t size = std::ranges::fold_left(
      rows | std::views::transform([](const OrderedRow& row) -> std::size_t {
        return RowBytes(row.Value).size();
      }),
      Header::kBytes + (rows.size() * Entry::kBytes), std::plus{});
  if (size > kMaxDecodedBytes) {
    throw UnencodableChunk{
        std::format("it decodes to {} bytes, over the {} byte limit", size,
                    kMaxDecodedBytes)};
  }

  std::vector<std::byte> decoded;
  decoded.reserve(size);
  std::ranges::copy(Header::Encode(static_cast<std::uint32_t>(rows.size())),
                    std::back_inserter(decoded));

  std::size_t offset = 0;
  for (const OrderedRow& row : rows) {
    std::ranges::copy(
        Entry::Encode(row.Order, static_cast<std::uint32_t>(offset), row.Value),
        std::back_inserter(decoded));
    offset += RowBytes(row.Value).size();
  }

  for (const OrderedRow& row : rows) {
    std::ranges::copy(RowBytes(row.Value), std::back_inserter(decoded));
  }

  ZstdCompressor zstd{level};
  std::vector<std::byte> stored(1 + zstd.CompressBound(decoded.size()));
  stored.front() = std::byte{kFormat};
  const auto frame = zstd.Compress(decoded, std::span{stored}.subspan(1));
  stored.resize(1 + frame.size());
  return stored;
}

auto Chunk::Find(std::int64_t ord) const -> std::optional<Row> {
  const auto found = std::ranges::lower_bound(entries_, ord, {}, &Entry::Order);
  if (found == entries_.end() || found->Order() != ord) {
    return std::nullopt;
  }

  return found->Value();
}

}  // namespace smolqlite
