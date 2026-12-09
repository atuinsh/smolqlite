#include "read.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../../algos.hpp"
#include "../../chunk.hpp"
#include "../../compressors/zstd.hpp"
#include "../../tables/tables.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::fxns::priv {

auto Read::operator()(sqlextpp::Context& ctx, std::int64_t configId,
                      std::optional<sqlextpp::AnyValue> inlineColumn,
                      sqlextpp::AnyValue group, std::int64_t ord) const
    -> std::optional<Result> {
  if (!inlineColumn) {
    return std::nullopt;
  }

  if (const auto* const blob =
          std::get_if<std::span<const std::byte>>(&*inlineColumn);
      blob == nullptr || !blob->empty()) {
    return inlineColumn;
  }

  ZstdCompressor zstd;
  const auto decode = [configId, &zstd](
                          std::int64_t chunk_id,
                          std::span<const std::byte> stored) -> Chunk {
    try {
      return Chunk::Decode(stored, zstd);
    } catch (const CorruptChunk& err) {
      throw CorruptChunk{configId, chunk_id, err};
    } catch (const OversizedChunk& err) {
      throw OversizedChunk{configId, chunk_id, err};
    }
  };

  auto covering = tables::Chunks{ctx.Db(), configId}.Covering(group, ord);
  while (const auto stored = covering.Next()) {
    const Chunk chunk = decode(stored->Id, stored->Data);

    const auto row = chunk.Find(ord);
    if (!row) {
      continue;
    }

    return std::visit(
        Overloaded{
            [](std::string_view text) -> Result { return std::string{text}; },
            [](std::span<const std::byte> blob) -> Result {
              return std::vector<std::byte>{blob.begin(), blob.end()};
            },
        },
        *row);
  }

  return inlineColumn;
}

}  // namespace smolqlite::fxns::priv
