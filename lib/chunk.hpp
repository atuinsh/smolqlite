#ifndef SMOLQLITE_CHUNK_HPP
#define SMOLQLITE_CHUNK_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "tpac/bits.hpp"
#include "tpac/endian.hpp"
#include "tpac/opaque.hpp"
#include "tpac/record.hpp"

namespace smolqlite {

struct Chunk {
  static constexpr std::uint8_t kFormat = 1;
  static constexpr std::size_t kMaxDecodedBytes = 64UZ * 1024 * 1024;

  using Row = std::variant<std::string_view, std::span<const std::byte>>;

  struct OrderedRow {
    std::int64_t Order;
    Row Value;
  };

  Chunk(const Chunk&) = delete;
  Chunk(Chunk&&) noexcept = default;
  auto operator=(const Chunk&) -> Chunk& = delete;
  auto operator=(Chunk&&) noexcept -> Chunk& = default;
  ~Chunk() = default;

  [[nodiscard]] static auto Decode(std::span<const std::byte> stored) -> Chunk;

  [[nodiscard]] static auto Encode(std::span<const OrderedRow> rows, int level)
      -> std::vector<std::byte>;

  [[nodiscard]] auto Find(std::int64_t ord) const -> std::optional<Row>;

 private:
  class Header {
    static constexpr std::size_t kReservedBytes = 12;

    struct Count : tpac::Member<tpac::LE<std::uint32_t>> {};
    struct Reserved : tpac::Member<tpac::Opaque<kReservedBytes>> {};

    using Layout = tpac::Record<Count, Reserved>;

   public:
    static constexpr std::size_t kBytes = sizeof(Layout);

    explicit Header(std::span<const std::byte> decoded);

    [[nodiscard]] static auto Encode(std::uint32_t count)
        -> std::array<std::byte, kBytes>;

    [[nodiscard]] auto EntryCount() const noexcept -> std::size_t {
      return entry_count_;
    }

   private:
    std::size_t entry_count_;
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
          std::span<const std::byte> rows, std::size_t index);

    [[nodiscard]] static auto Encode(std::int64_t order, std::uint32_t offset,
                                     const Row& value)
        -> std::array<std::byte, kBytes>;

    [[nodiscard]] auto Order() const noexcept -> std::int64_t { return order_; }

    [[nodiscard]] auto Value() const noexcept -> const Row& { return value_; }

   private:
    std::int64_t order_;
    Row value_;
  };

  Chunk(std::vector<std::byte> decoded, const Header& header);

  std::vector<std::byte> decoded_;
  std::vector<Entry> entries_;
};

struct CorruptChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit CorruptChunk(std::string_view reason)
      : sqlextpp::exception::Base(std::string{reason}) {}

  [[nodiscard]] CorruptChunk(std::int64_t config, std::int64_t chunk,
                             const CorruptChunk& cause)
      : sqlextpp::exception::Base(
            std::format("chunk {} of _smolqlite_{}_chunks is corrupt: {}",
                        chunk, config, cause.what())) {}
};

struct OversizedChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit OversizedChunk(std::size_t size)
      : sqlextpp::exception::Base(
            std::format("it decodes to {} bytes, over the {} byte limit", size,
                        Chunk::kMaxDecodedBytes)) {}

  [[nodiscard]] OversizedChunk(std::int64_t config, std::int64_t chunk,
                               const OversizedChunk& cause)
      : sqlextpp::exception::Base(std::format(
            "chunk {} of _smolqlite_{}_chunks is too large to read: {}", chunk,
            config, cause.what())) {}
};

struct UnencodableChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit UnencodableChunk(std::string_view reason)
      : sqlextpp::exception::Base(
            std::format("cannot encode a chunk: {}", reason)) {}
};

}  // namespace smolqlite

#endif  // SMOLQLITE_CHUNK_HPP
