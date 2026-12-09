#include "read.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../../algos.hpp"
#include "../../chunk.hpp"
#include "../../compressors/zstd.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::fxns::priv {

namespace {

constexpr std::string_view kLookupSql = R"(
SELECT id, data FROM main._smolqlite_{}_chunks
 WHERE grp = ?1 AND first_ord <= ?2 AND last_ord >= ?2
 ORDER BY first_ord DESC)";

}  // namespace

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

  const auto db = ctx.Db();
  auto lookup = db.Prepare(std::format(kLookupSql, configId));
  lookup.Bind(group, ord);

  while (lookup.Step()) {
    const Chunk chunk = decode(
        lookup.Int(0), lookup.Blob(1).value_or(std::span<const std::byte>{}));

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
