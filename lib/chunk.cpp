#include "chunk.hpp"

#include <algorithm>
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

auto Chunk::Find(std::int64_t ord) const -> std::optional<Row> {
  const auto found = std::ranges::lower_bound(entries_, ord, {}, &Entry::Order);
  if (found == entries_.end() || found->Order() != ord) {
    return std::nullopt;
  }

  return found->Value();
}

}  // namespace smolqlite
