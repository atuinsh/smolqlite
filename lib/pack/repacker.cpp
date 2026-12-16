#include "repacker.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <vector>

#include "chunk_builder.hpp"
#include "column_pass.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/select.hpp"

namespace smolqlite::pack {

Repacker::Repacker(ColumnPass& pass, TierId target, const Tier& tier)
    : pass_(pass),
      writer_(pass, target, tier),
      decoder_(pass.Chunks.Decoder()) {}

void Repacker::Repack(const sqlextpp::AnyValue& group,
                      const tables::Chunks::Source& source, std::ptrdiff_t gap,
                      ChunkBuilder& pending) {
  const auto& [id, orders] = source.Chunk;

  // The user table is authoritative. Walk both ordered streams once, including
  // across holes where a real empty blob happens to look like a marker.
  auto packed = pass_.Merged.PackedOrders(group, orders);
  auto live = packed.begin();
  if (live == packed.end()) {
    pass_.Retire(group, source);
    return;
  }

  const auto chunk = pass_.Chunks.Decode(id, decoder_);
  const auto rows = chunk.Rows();
  if (rows.front().Order != orders.First || rows.back().Order != orders.Last) {
    throw CorruptChunk{
        std::format("chunk {} does not match its order range", id)};
  }

  // The decoded chunk owns its rows. Retire the source before any flush
  // so training never counts both the original bytes and their replacement.
  pass_.Retire(group, source);

  std::ranges::for_each(rows, [&](const Chunk::OrderedRow& row) -> void {
    live = std::ranges::find_if(
        live, packed.end(),
        std::bind_back(std::ranges::greater_equal{}, row.Order));
    if (live == packed.end() || *live != row.Order) {
      return;
    }
    ++live;

    const ChunkBuilder::Row candidate{
        .Data = row,
        .IdleSince = source.IdleSince,
        .Gap = gap,
    };
    if (!pending.Accepts(candidate)) {
      writer_.Write(group, pending);
      pending = writer_.NewChunk();
    }
    pending.Append(candidate);
  });
}

void Repacker::Flush(const sqlextpp::AnyValue& group,
                     const ChunkBuilder& pending) {
  if (!pending.Empty()) {
    writer_.Write(group, pending);
  }
}

}  // namespace smolqlite::pack
