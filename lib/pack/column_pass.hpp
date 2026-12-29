#ifndef SMOLQLITE_PACK_COLUMN_PASS_HPP
#define SMOLQLITE_PACK_COLUMN_PASS_HPP

#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>

#include "column_dictionary.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/dead.hpp"
#include "smolqlite/tables/merged.hpp"
#include "smolqlite/tables/sweep.hpp"
#include "sqlextpp/sql3/any_value.hpp"

namespace sqlextpp {
enum class TextEncoding : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite {
class ChunkCache;
}  // namespace smolqlite

namespace smolqlite::pack {

/// State shared by inline packing and all promotions of one column.
struct ColumnPass {
  tables::Merged Merged;
  tables::Chunks Chunks;
  tables::Dead Dead;
  tables::Sweep Sweep;
  ColumnDictionary Dictionary;
  ChunkCache& Cache;
  sqlextpp::TextEncoding Encoding;
  std::chrono::steady_clock::time_point Deadline;

  // Prepare only for tables this pass writes, after EnsureTiering has
  // migrated the chunk table. Finalize all statements when the pass ends.
  std::optional<tables::Chunks::Writer> ChunkWrites = std::nullopt;
  std::optional<tables::Chunks::Rewriter> ChunkRewrites = std::nullopt;
  std::optional<tables::Dead::Writer> DeadWrites = std::nullopt;
  std::optional<tables::Merged::Writer> MergedWrites = std::nullopt;
  std::optional<tables::Merged::Rewriter> MergedRewrites = std::nullopt;

  [[nodiscard]] auto ChunkQueries() -> tables::Chunks::Writer& {
    return ChunkWrites ? *ChunkWrites : ChunkWrites.emplace(Chunks);
  }

  [[nodiscard]] auto ChunkRewriteQueries() -> tables::Chunks::Rewriter& {
    return ChunkRewrites ? *ChunkRewrites : ChunkRewrites.emplace(Chunks);
  }

  [[nodiscard]] auto DeadQueries() -> tables::Dead::Writer& {
    return DeadWrites ? *DeadWrites : DeadWrites.emplace(Dead);
  }

  [[nodiscard]] auto MergedQueries() -> tables::Merged::Writer& {
    return MergedWrites ? *MergedWrites : MergedWrites.emplace(Merged);
  }

  [[nodiscard]] auto MergedRewriteQueries() -> tables::Merged::Rewriter& {
    return MergedRewrites ? *MergedRewrites : MergedRewrites.emplace(Merged);
  }

  void Retire(const sqlextpp::AnyValue& group,
              const tables::Chunks::Source& source) {
    ChunkRewriteQueries().Delete(source.Chunk.Id);
    Dictionary.Removed(source.StoredBytes);
    DeadQueries().Forget(group, source.Chunk.Orders);
  }

  [[nodiscard]] auto Expired() const -> bool {
    return std::chrono::steady_clock::now() >= Deadline;
  }
};

}  // namespace smolqlite::pack

#endif  // SMOLQLITE_PACK_COLUMN_PASS_HPP
