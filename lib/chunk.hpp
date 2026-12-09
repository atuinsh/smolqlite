#ifndef SMOLQLITE_CHUNK_HPP
#define SMOLQLITE_CHUNK_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "sqlextpp/exception.hpp"

namespace smolqlite {

struct CorruptChunk final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit CorruptChunk(std::string_view reason);

  [[nodiscard]] CorruptChunk(std::int64_t config, std::int64_t chunk,
                             const CorruptChunk& cause);
};

struct Chunk {
  static constexpr std::uint8_t kFormat = 1;
  static constexpr std::size_t kMaxDecodedBytes = 64UZ * 1024 * 1024;

  using Row = std::variant<std::string_view, std::span<const std::byte>>;

  [[nodiscard]] static auto Decode(std::span<const std::byte> stored) -> Chunk;

  [[nodiscard]] auto Find(std::int64_t ord) const -> std::optional<Row>;

 private:
  Chunk(std::vector<std::byte> decoded, std::size_t count) noexcept;

  std::vector<std::byte> decoded_;
  std::size_t count_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_CHUNK_HPP
