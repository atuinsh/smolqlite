#include "read.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>

#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/tables/config.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/aux_data.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/storage_class.hpp"

namespace smolqlite::fxns::priv {

namespace {

constexpr std::size_t kConfigIdArgument = 0;

struct DbEncoding {
  [[nodiscard]] explicit DbEncoding(sqlextpp::Sqlite3 db)
      : Encoding(db.Encoding()) {}

  sqlextpp::TextEncoding Encoding;
};

struct AttachedDb final : public sqlextpp::exception::Base {
  [[nodiscard]] AttachedDb()
      : sqlextpp::exception::Base(
            "smolqlite can't read packed values when another database is "
            "attached; detach every attached database first") {}
};

}  // namespace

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
  if (inlineColumn.Class() == sqlextpp::StorageClass::kText &&
      inlineColumn.Encoding() != sqlextpp::TextEncoding::kUtf8) {
    auto text = inlineColumn.As<sqlextpp::EncodedTextView>();
    text.Encoding = ctx.AuxData()
                        .TryEmplace<DbEncoding, kConfigIdArgument>(ctx.Db())
                        .first.Encoding;
    return text;
  }

  if (inlineColumn.Class() != sqlextpp::StorageClass::kBlob ||
      !inlineColumn.As<std::span<const std::byte>>().empty()) {
    return inlineColumn;
  }

  const auto* const order = ord ? std::get_if<std::int64_t>(&*ord) : nullptr;
  if (!group || order == nullptr) {
    return inlineColumn;
  }

  const auto db = ctx.Db();
  if (db.HasAttachedDbs()) {
    throw AttachedDb{};
  }

  return ChunkCache::Of(db, ConfigId{configId})
      .and_then([&](ChunkCache& cache) -> std::optional<Chunk::Row> {
        return cache.Find(*group, *order);
      })
      .transform([](const Chunk::Row& row) -> Result { return Result{row}; })
      .value_or(inlineColumn);
}

}  // namespace smolqlite::fxns::priv
