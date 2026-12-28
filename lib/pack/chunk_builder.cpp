#include "chunk_builder.hpp"

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <span>
#include <variant>
#include <vector>

#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "sqlextpp/ranges.hpp"
#include "sqlextpp/sql3/string.hpp"

namespace smolqlite::pack {

auto ChunkBuilder::Accepts(const Row& row) const -> bool {
  const auto& value = row.Data.Value;
  const std::size_t size = Chunk::DecodedBytes(
      rows_.size() + 1, bytes_.size() + value.Bytes().size());
  if (Empty()) {
    return size <= Chunk::kMaxDecodedBytes;
  }

  // A dump can bring text from another database encoding. The chunk header
  // has room for just one encoding, and blobs are independent of it.
  const auto* text = std::get_if<sqlextpp::EncodedTextView>(&value);
  return row.Gap == gap_ && size <= target_bytes_ &&
         (text == nullptr || !encoding_ || *encoding_ == text->Encoding);
}

void ChunkBuilder::Append(const Row& row) {
  const auto& [order, value] = row.Data;
  if (const auto* text = std::get_if<sqlextpp::EncodedTextView>(&value)) {
    encoding_ = text->Encoding;
  }
  const auto bytes = value.Bytes();
  gap_ = row.Gap;
  idle_since_ = Empty() ? row.IdleSince : std::max(idle_since_, row.IdleSince);
  rows_.push_back({
      .Order = order,
      .Type = value.Class(),
      .Offset = bytes_.size(),
      .Size = bytes.size(),
  });
  AppendRange(bytes_, bytes);
}

auto ChunkBuilder::Build() const -> Chunk {
  const auto rows =
      rows_ |
      std::views::transform([this](const Slot& row) -> Chunk::OrderedRow {
        return {
            .Order = row.Order,
            .Value =
                Chunk::Row{row.Type,
                           std::span{bytes_}.subspan(row.Offset, row.Size),
                           encoding_.value_or(sqlextpp::TextEncoding::kUtf8)},
        };
      }) |
      sqlextpp::ToVector{};
  return Chunk::Of(rows);
}

}  // namespace smolqlite::pack
