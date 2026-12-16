#include "chunk.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "algos.hpp"

namespace smolqlite {

namespace {

constexpr std::array kTextEncodings = {
    sqlextpp::TextEncoding::kUtf8,
    sqlextpp::TextEncoding::kUtf16le,
    sqlextpp::TextEncoding::kUtf16be,
};

[[nodiscard]] auto TextEncodingOf(std::span<const Chunk::OrderedRow> rows)
    -> sqlextpp::TextEncoding {
  auto encodings =
      rows | std::views::transform(&Chunk::OrderedRow::Value) |
      std::views::filter([](const Chunk::Row& row) -> bool {
        return std::holds_alternative<sqlextpp::EncodedTextView>(row);
      }) |
      std::views::transform(
          [](const Chunk::Row& row) -> sqlextpp::TextEncoding {
            return std::get<sqlextpp::EncodedTextView>(row).Encoding;
          });
  if (std::ranges::empty(encodings)) {
    return sqlextpp::TextEncoding::kUtf8;
  }

  const sqlextpp::TextEncoding encoding = *encodings.begin();
  if (const auto other =
          std::ranges::find_if(encodings,
                               [encoding](sqlextpp::TextEncoding next) -> bool {
                                 return next != encoding;
                               });
      other != encodings.end()) {
    throw UnencodableChunk{std::format("it mixes text encodings {} and {}",
                                       std::to_underlying(encoding),
                                       std::to_underlying(*other))};
  }

  return encoding;
}

}  // namespace

Chunk::Row::Row(sqlextpp::StorageClass type, std::span<const std::byte> bytes,
                sqlextpp::TextEncoding encoding)
    : variant([&] -> variant {
        switch (type) {
          case sqlextpp::StorageClass::kText:
            return sqlextpp::EncodedTextView{
                .Bytes = bytes,
                .Encoding = encoding,
            };
          case sqlextpp::StorageClass::kBlob:
            return bytes;
          case sqlextpp::StorageClass::kInteger:
          case sqlextpp::StorageClass::kReal:
          case sqlextpp::StorageClass::kNull:
            break;
        }

        throw sqlextpp::exception::TypeMismatch{"TEXT or BLOB", type};
      }()) {}

auto Chunk::Row::Class() const -> sqlextpp::StorageClass {
  return std::visit(
      Overloaded{
          [](sqlextpp::EncodedTextView) -> sqlextpp::StorageClass {
            return sqlextpp::StorageClass::kText;
          },
          [](std::span<const std::byte>) -> sqlextpp::StorageClass {
            return sqlextpp::StorageClass::kBlob;
          },
      },
      *this);
}

auto Chunk::Row::Bytes() const -> std::span<const std::byte> {
  return std::visit(
      Overloaded{
          [](sqlextpp::EncodedTextView text) -> std::span<const std::byte> {
            return text.Bytes;
          },
          [](std::span<const std::byte> blob) -> std::span<const std::byte> {
            return blob;
          },
      },
      *this);
}

Chunk::Chunk(ByteBuffer decoded, const Header& header)
    : decoded_(std::move(decoded)), entries_([&] -> std::vector<Entry> {
        const std::size_t count = header.EntryCount();
        const std::span<const std::byte> table =
            std::span{decoded_}.subspan(Header::kBytes, count * Entry::kBytes);
        const std::span<const std::byte> rows =
            std::span{decoded_}.subspan(Header::kBytes + table.size());

        return std::views::zip_transform(
                   [&](std::size_t index,
                       std::span<const std::byte> record) -> Entry {
                     return Entry{record.first<Entry::kBytes>(), rows, index,
                                  header.TextEncoding()};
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
  if (layout.Get<Reserved>() != std::array<std::byte, kReservedBytes>{}) {
    throw CorruptChunk{"its header sets reserved bytes"};
  }

  const std::uint8_t encoding = layout.Get<Encoding>();
  if (encoding >= kTextEncodings.size()) {
    throw CorruptChunk{
        std::format("its header has text encoding {}, which format {} does "
                    "not know",
                    encoding, kFormat)};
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
  text_encoding_ = kTextEncodings.at(encoding);
}

auto Chunk::Header::Encode(std::uint32_t count, sqlextpp::TextEncoding encoding)
    -> std::array<std::byte, kBytes> {
  const auto code = static_cast<std::uint8_t>(
      std::ranges::find(kTextEncodings, encoding) - kTextEncodings.begin());
  return Layout{count, code, {}}.Bytes();
}

Chunk::Entry::Entry(std::span<const std::byte, kBytes> record,
                    std::span<const std::byte> rows, std::size_t index,
                    sqlextpp::TextEncoding encoding) {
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

  value_ = Row{type, rows.subspan(offset, length), encoding};
}

auto Chunk::Entry::Encode(std::int64_t order, std::uint32_t offset,
                          const Row& value) -> std::array<std::byte, kBytes> {
  const auto length = static_cast<std::uint32_t>(value.Bytes().size());
  return Layout{order, offset,
                LengthAndFlags::WireType{length, value.Class(), 0}}
      .Bytes();
}

auto Chunk::Frame(std::span<const std::byte> stored)
    -> std::span<const std::byte> {
  if (stored.empty()) {
    throw CorruptChunk{"it is empty"};
  }

  if (const auto format = std::to_integer<std::uint8_t>(stored.front());
      format != kFormat) {
    throw CorruptChunk{
        std::format("its format is {}, not {}", format, kFormat)};
  }

  return stored.subspan(1);
}

auto Chunk::Of(std::span<const OrderedRow> rows) -> Chunk {
  auto decoded = Decoded(rows);
  const Header header{decoded};
  return Chunk{std::move(decoded), header};
}

auto Chunk::Decoded(std::span<const OrderedRow> rows) -> ByteBuffer {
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

  const sqlextpp::TextEncoding encoding = TextEncodingOf(rows);
  const std::size_t size = DecodedBytes(
      rows.size(), std::ranges::fold_left(
                       rows | std::views::transform(
                                  [](const OrderedRow& row) -> std::size_t {
                                    return row.Value.Bytes().size();
                                  }),
                       0UZ, std::plus{}));
  if (size > kMaxDecodedBytes) {
    throw UnencodableChunk{
        std::format("it decodes to {} bytes, over the {} byte limit", size,
                    kMaxDecodedBytes)};
  }

  ByteBuffer decoded;
  decoded.reserve(size);
  decoded.append_range(
      Header::Encode(static_cast<std::uint32_t>(rows.size()), encoding));

  std::size_t offset = 0;
  for (const OrderedRow& row : rows) {
    decoded.append_range(Entry::Encode(
        row.Order, static_cast<std::uint32_t>(offset), row.Value));
    offset += row.Value.Bytes().size();
  }

  for (const OrderedRow& row : rows) {
    decoded.append_range(row.Value.Bytes());
  }

  return decoded;
}

auto Chunk::Find(std::int64_t ord) const -> std::optional<Row> {
  // Orders often run consecutively. Unsigned subtraction also handles
  // distances across the full range of signed SQLite integers.
  const auto offset = static_cast<std::size_t>(
      static_cast<std::uint64_t>(ord) -
      static_cast<std::uint64_t>(entries_.front().Order()));
  for (const std::size_t index : {offset, last_found_ + 1, last_found_ - 1}) {
    if (index < entries_.size() && entries_[index].Order() == ord) {
      last_found_ = index;
      return entries_[index].Value();
    }
  }

  const auto found = std::ranges::lower_bound(entries_, ord, {}, &Entry::Order);
  if (found == entries_.end() || found->Order() != ord) {
    return std::nullopt;
  }

  last_found_ = static_cast<std::size_t>(found - entries_.begin());
  return found->Value();
}

}  // namespace smolqlite
