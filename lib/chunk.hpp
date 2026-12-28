#ifndef SMOLQLITE_CHUNK_HPP
#define SMOLQLITE_CHUNK_HPP

#include <fmt/format.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "buffer.hpp"
#include "compressors/compressors.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/sql3/string.hpp"
#include "tables/config.hpp"
#include "tpac/bits.hpp"
#include "tpac/endian.hpp"
#include "tpac/opaque.hpp"
#include "tpac/record.hpp"

namespace smolqlite {

struct Chunk {
  static constexpr std::uint8_t kFormat = 1;
  static constexpr std::size_t kMaxDecodedBytes = 64UZ * 1024 * 1024;

  struct Row
      : std::variant<sqlextpp::EncodedTextView, std::span<const std::byte>> {
    using variant::variant;

    Row() = default;

    Row(sqlextpp::StorageClass type, std::span<const std::byte> bytes,
        sqlextpp::TextEncoding encoding);

    [[nodiscard]] auto Class() const -> sqlextpp::StorageClass;

    [[nodiscard]] auto Bytes() const -> std::span<const std::byte>;
  };

  struct OrderedRow {
    std::int64_t Order;
    Row Value;
  };

  Chunk(const Chunk&) = delete;
  Chunk(Chunk&&) noexcept = default;
  auto operator=(const Chunk&) -> Chunk& = delete;
  auto operator=(Chunk&&) noexcept -> Chunk& = default;
  ~Chunk() = default;

  template <Decompressor D>
  [[nodiscard]] static auto Decode(std::span<const std::byte> stored,
                                   D& decoder) -> Chunk;

  [[nodiscard]] static auto Of(std::span<const OrderedRow> rows) -> Chunk;

  template <Compressor C>
  [[nodiscard]] auto Encode(C& compressor) const -> ByteBuffer;

  template <Decompressor D>
  [[nodiscard]] static auto Decompress(std::span<const std::byte> stored,
                                       D& decoder) -> ByteBuffer;

  [[nodiscard]] static constexpr auto DecodedBytes(
      std::size_t rowCount, std::size_t valueBytes) noexcept -> std::size_t {
    return Header::kBytes + (rowCount * Entry::kBytes) + valueBytes;
  }

  [[nodiscard]] auto Find(std::int64_t ord) const -> std::optional<Row>;

  [[nodiscard]] auto Rows() const {
    return entries_ |
           std::views::transform([](const Entry& entry) -> OrderedRow {
             return {.Order = entry.Order(), .Value = entry.Value()};
           });
  }

  [[nodiscard]] auto SizeBytes() const noexcept -> std::size_t {
    return decoded_.capacity() + (entries_.capacity() * sizeof(Entry));
  }

 private:
  class Header {
    static constexpr std::size_t kReservedBytes = 11;

    struct Count : tpac::Member<tpac::LE<std::uint32_t>> {};
    struct Encoding : tpac::Member<tpac::LE<std::uint8_t>> {};
    // IWYU pragma: no_forward_declare tpac::Opaque
    struct Reserved : tpac::Member<tpac::Opaque<kReservedBytes>> {};

    using Layout = tpac::Record<Count, Encoding, Reserved>;

   public:
    static constexpr std::size_t kBytes = sizeof(Layout);

    explicit Header(std::span<const std::byte> decoded);

    [[nodiscard]] static auto Encode(std::uint32_t count,
                                     sqlextpp::TextEncoding encoding)
        -> std::array<std::byte, kBytes>;

    [[nodiscard]] auto EntryCount() const noexcept -> std::size_t {
      return entry_count_;
    }

    [[nodiscard]] auto TextEncoding() const noexcept -> sqlextpp::TextEncoding {
      return text_encoding_;
    }

   private:
    std::size_t entry_count_;
    sqlextpp::TextEncoding text_encoding_;
  };

  class Entry {
    static constexpr std::size_t kLengthBits = 26;

    struct Length : tpac::Field<std::uint32_t, kLengthBits> {};
    struct Type : tpac::Field<sqlextpp::StorageClass, 3> {};
    struct Reserved : tpac::Field<std::uint8_t, 3> {};

    static_assert(std::to_underlying(sqlextpp::StorageClass::kNull) <
                  (std::uint32_t{1} << Type::kWidth));

    struct Ord : tpac::Member<tpac::LE<std::int64_t>> {};
    struct Offset : tpac::Member<tpac::LE<std::uint32_t>> {};
    struct LengthAndFlags
        : tpac::Member<
              tpac::Bits<tpac::LE<std::uint32_t>, Length, Type, Reserved>> {};

    using Layout = tpac::Record<Ord, Offset, LengthAndFlags>;

   public:
    static constexpr std::size_t kBytes = sizeof(Layout);

    Entry(std::span<const std::byte, kBytes> record,
          std::span<const std::byte> rows, std::size_t index,
          sqlextpp::TextEncoding encoding);

    [[nodiscard]] static auto Encode(std::int64_t order, std::uint32_t offset,
                                     const Row& value)
        -> std::array<std::byte, kBytes>;

    [[nodiscard]] auto Order() const noexcept -> std::int64_t { return order_; }

    [[nodiscard]] auto Value() const noexcept -> const Row& { return value_; }

   private:
    std::int64_t order_;
    Row value_;
  };

  Chunk(ByteBuffer decoded, const Header& header);

  [[nodiscard]] static auto Frame(std::span<const std::byte> stored)
      -> std::span<const std::byte>;

  // TODO(markovejnovic): This method sucks. In general I don't think we should
  //                      be decoding from a span of rows into a new vector,
  //                      which we'll end up compressing one more time into yet
  //                      another vector, but, for now, this is good enough.
  [[nodiscard]] static auto Decoded(std::span<const OrderedRow> rows)
      -> ByteBuffer;

  ByteBuffer decoded_;
  std::vector<Entry> entries_;
  mutable std::size_t last_found_ = 0;
};

struct CorruptChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit CorruptChunk(std::string_view reason)
      : sqlextpp::exception::Base(std::string{reason}) {}

  [[nodiscard]] CorruptChunk(ConfigId config, std::int64_t chunk,
                             const CorruptChunk& cause)
      : sqlextpp::exception::Base(
            fmt::format("chunk {} of _smolqlite_{}_chunks is corrupt: {}",
                        chunk, config, cause.what())) {}
};

struct OversizedChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit OversizedChunk(std::size_t size)
      : sqlextpp::exception::Base(
            fmt::format("it decodes to {} bytes, over the {} byte limit", size,
                        Chunk::kMaxDecodedBytes)) {}

  [[nodiscard]] OversizedChunk(ConfigId config, std::int64_t chunk,
                               const OversizedChunk& cause)
      : sqlextpp::exception::Base(fmt::format(
            "chunk {} of _smolqlite_{}_chunks is too large to read: {}", chunk,
            config, cause.what())) {}
};

struct MissingChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] MissingChunk(ConfigId config, std::int64_t chunk)
      : sqlextpp::exception::Base(fmt::format(
            "chunk {} of _smolqlite_{}_chunks is missing", chunk, config)) {}
};

struct UnencodableChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit UnencodableChunk(std::string_view reason)
      : sqlextpp::exception::Base(
            fmt::format("cannot encode a chunk: {}", reason)) {}
};

template <Decompressor D>
auto Chunk::Decode(std::span<const std::byte> stored, D& decoder) -> Chunk {
  auto decoded = Decompress(stored, decoder);
  const Header header{decoded};
  return Chunk{std::move(decoded), header};
}

template <Compressor C>
auto Chunk::Encode(C& compressor) const -> ByteBuffer {
  ByteBuffer stored(1 + compressor.CompressBound(decoded_.size()));
  stored.front() = std::byte{kFormat};
  const auto frame =
      compressor.Compress(decoded_, std::span{stored}.subspan(1));
  stored.resize(1 + frame.size());
  return stored;
}

template <Decompressor D>
auto Chunk::Decompress(std::span<const std::byte> stored, D& decoder)
    -> ByteBuffer {
  const auto frame = Frame(stored);
  try {
    const std::size_t size = decoder.DecompressedSize(frame);
    if (size > kMaxDecodedBytes) {
      throw OversizedChunk{size};
    }

    ByteBuffer decoded(size);
    if (const auto written = decoder.Decompress(frame, decoded).size();
        written != size) {
      throw CorruptChunk{
          fmt::format("it decoded to {} bytes, not the {} its frame records",
                      written, size),
      };
    }

    return decoded;
  } catch (const CompressorError& err) {
    throw CorruptChunk{err.what()};
  }
}

}  // namespace smolqlite

#endif  // SMOLQLITE_CHUNK_HPP
