#include "read.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "smolqlite/algos.hpp"
#include "smolqlite/chunk.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/tables/config.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/aux_data.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/database.hpp"
#include "sqlextpp/sql3/identifier.hpp"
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

constexpr std::string_view kMain = "main";

constexpr std::ptrdiff_t kMainAndTemp = 2;

constexpr std::size_t kUidArgument = 4;

struct MissingConfig final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit MissingConfig(const tables::Config::Ids& ids)
      : sqlextpp::exception::Base(
            std::format("no database holds _smolqlite_config id {} with uid {}",
                        ids.Id, ids.Uid)) {}
};

struct AmbiguousConfig final : public sqlextpp::exception::Base {
  [[nodiscard]] AmbiguousConfig(const tables::Config::Ids& ids,
                                const std::vector<std::string>& schemas)
      : sqlextpp::exception::Base(std::format(
            "databases {} all hold _smolqlite_config id {} with uid {}; detach "
            "all but one",
            schemas, ids.Id, ids.Uid)) {}
};

[[nodiscard]] auto HasAttachments(sqlextpp::Sqlite3 db) -> bool {
  auto database = db.Databases().begin();
  std::ranges::advance(database, kMainAndTemp);
  return database != std::default_sentinel;
}

[[nodiscard]] auto Holders(sqlextpp::Sqlite3 db, const tables::Config::Ids& ids)
    -> std::vector<std::string> {
  return db.Databases() |
         std::views::transform([](std::string_view schema) -> std::string {
           return std::string{schema};
         }) |
         std::views::filter([db, &ids](const std::string& schema) -> bool {
           return tables::Config{db, sqlextpp::Identifier{schema}}.Holds(ids);
         }) |
         std::ranges::to<std::vector>();
}

[[nodiscard]] auto FindInMain(sqlextpp::Sqlite3 db,
                              const tables::Config::Ids& ids,
                              const sqlextpp::AnyValue& group, std::int64_t ord)
    -> std::optional<Chunk::Row> {
  return ChunkCache::Of(db, ids.Id)
      .and_then([&](ChunkCache& cache) -> std::optional<Chunk::Row> {
        if (!cache.HasConfigUid(ids.Uid)) {
          throw MissingConfig{ids};
        }

        return cache.Find(group, ord);
      });
}

class Source {
 public:
  [[nodiscard]] Source(sqlextpp::Sqlite3 db, const tables::Config::Ids& ids)
      : ids_(ids) {
    const auto holders = Holders(db, ids);
    if (holders.empty()) {
      throw MissingConfig{ids};
    }

    if (holders.size() > 1) {
      throw AmbiguousConfig{ids, holders};
    }

    if (holders.front() == kMain) {
      cache_ = ChunkCache::Of(db, ids.Id);
      return;
    }

    owned_ = std::make_unique<ChunkCache>(
        db, sqlextpp::Identifier{holders.front()}, ids.Id);
    cache_.emplace(*owned_);
  }

  [[nodiscard]] auto Find(const tables::Config::Ids& ids,
                          const sqlextpp::AnyValue& group, std::int64_t ord)
      -> std::optional<Chunk::Row> {
    if (ids != ids_) {
      throw MissingConfig{ids};
    }

    return cache_.and_then([&](ChunkCache& cache) -> std::optional<Chunk::Row> {
      return cache.Find(group, ord);
    });
  }

 private:
  tables::Config::Ids ids_;
  std::unique_ptr<ChunkCache> owned_;
  std::optional<ChunkCache&> cache_;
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
                      std::optional<sqlextpp::AnyValue> ord,
                      std::int64_t uid) const -> Result {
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

  const tables::Config::Ids ids{
      .Id = ConfigId{configId},
      .Uid = ConfigUid{uid},
  };
  const auto db = ctx.Db();
  const auto row =
      HasAttachments(db)
          ? ctx.AuxData().TryEmplace<Source, kUidArgument>(db, ids).first.Find(
                ids, *group, *order)
          : FindInMain(db, ids, *group, *order);
  return row
      .transform(
          [](const Chunk::Row& found) -> Result { return Result{found}; })
      .value_or(inlineColumn);
}

}  // namespace smolqlite::fxns::priv
