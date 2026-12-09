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

#include "../../chunk.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::fxns::priv {

namespace {

constexpr std::string_view kLookupSql = R"(
SELECT id, data FROM main._smolqlite_{}_chunks
 WHERE grp = ?1 AND first_ord <= ?2 AND last_ord >= ?2
 ORDER BY first_ord DESC)";

[[nodiscard]] auto IsPackedMarker(
    const std::optional<sqlextpp::AnyValue>& value) noexcept -> bool {
  if (!value) {
    return false;
  }

  const auto* const blob = std::get_if<std::span<const std::byte>>(&*value);
  return blob != nullptr && blob->empty();
}

struct ToOwned {
  auto operator()(std::string_view text) const -> Read::Result {
    return std::string{text};
  }

  auto operator()(std::span<const std::byte> blob) const -> Read::Result {
    return std::vector<std::byte>{blob.begin(), blob.end()};
  }
};

}  // namespace

auto Read::operator()(sqlextpp::Context& ctx, std::int64_t configId,
                      std::optional<sqlextpp::AnyValue> inlineColumn,
                      sqlextpp::AnyValue group, std::int64_t ord) const
    -> std::optional<Result> {
  if (!IsPackedMarker(inlineColumn)) {
    return inlineColumn;
  }

  const auto decode = [configId](std::int64_t chunk_id,
                                 std::span<const std::byte> stored) -> Chunk {
    try {
      return Chunk::Decode(stored);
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
    if (const auto row = chunk.Find(ord)) {
      return std::visit(ToOwned{}, *row);
    }
  }

  return inlineColumn;
}

}  // namespace smolqlite::fxns::priv
