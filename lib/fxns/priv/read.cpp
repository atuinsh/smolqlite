#include "read.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/storage_class.hpp"

namespace smolqlite::fxns::priv {

Read::Result::Result(const Chunk::Row& row)
    : Result(std::visit(
          Overloaded{
              [](sqlextpp::EncodedTextView text) -> Result { return text; },
              [](std::span<const std::byte> blob) -> Result {
                return sqlextpp::AnyValue{blob};
              },
          },
          row)) {}

auto Read::operator()(sqlextpp::Context& ctx, std::int64_t configId,
                      sqlextpp::Value inlineColumn,
                      std::optional<sqlextpp::AnyValue> group,
                      std::optional<sqlextpp::AnyValue> ord) const -> Result {
  if (inlineColumn.Class() != sqlextpp::StorageClass::kBlob ||
      !inlineColumn.As<std::span<const std::byte>>().empty()) {
    return inlineColumn;
  }

  const auto* const order = ord ? std::get_if<std::int64_t>(&*ord) : nullptr;
  if (!group || order == nullptr) {
    return inlineColumn;
  }

  return ChunkCache::Of(ctx.Db(), configId)
      .and_then([&](ChunkCache& cache) -> std::optional<Chunk::Row> {
        return cache.Find(*group, *order);
      })
      .transform([](const Chunk::Row& row) -> Result { return Result{row}; })
      .value_or(inlineColumn);
}

}  // namespace smolqlite::fxns::priv
