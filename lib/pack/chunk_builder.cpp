#include "chunk_builder.hpp"

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <span>
#include <vector>

#include "smolqlite/chunk.hpp"

namespace smolqlite::pack {

auto ChunkBuilder::Accepts(const Row& row) const -> bool {
  const std::size_t size =
      Chunk::DecodedBytes(rows_.size() + 1, bytes_.size() + row.Bytes.size());
  return Empty() ? size <= Chunk::kMaxDecodedBytes
                 : row.Gap == gap_ && size <= target_bytes_;
}

void ChunkBuilder::Append(const Row& row) {
  gap_ = row.Gap;
  idle_since_ = Empty() ? row.IdleSince : std::max(idle_since_, row.IdleSince);
  rows_.push_back({
      .Order = row.Order,
      .Type = row.Type,
      .Offset = bytes_.size(),
      .Size = row.Bytes.size(),
  });
  bytes_.append_range(row.Bytes);
}

auto ChunkBuilder::Build(sqlextpp::TextEncoding encoding) const -> Chunk {
  const auto rows =
      rows_ |
      std::views::transform([this,
                             encoding](const Slot& row) -> Chunk::OrderedRow {
        return {
            .Order = row.Order,
            .Value = Chunk::Row{row.Type,
                                std::span{bytes_}.subspan(row.Offset, row.Size),
                                encoding},
        };
      }) |
      std::ranges::to<std::vector>();
  return Chunk::Of(rows);
}

}  // namespace smolqlite::pack
