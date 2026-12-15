#include "read.hpp"

#include <algorithm>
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
#include "sqlextpp/sql3/client_data.hpp"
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

constexpr auto kAttachedConfigs = "smolqlite_attached_configs";

constexpr std::string_view kMain = "main";

constexpr std::string_view kTemp = "temp";

constexpr std::ptrdiff_t kMainAndTemp = 2;

constexpr std::size_t kUidArgument = 4;

struct MissingConfig final : public sqlextpp::exception::Base {
  [[nodiscard]] explicit MissingConfig(const tables::Config::Ids& ids)
      : sqlextpp::exception::Base(std::format(
            "no attached database holds _smolqlite_config id {} with uid {}",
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

[[nodiscard]] auto IsUnnamed(const sqlextpp::Database& database) -> bool {
  return database.File.empty() && database.Name != kMain &&
         database.Name != kTemp;
}

class AttachedConfigs {
 public:
  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db) -> AttachedConfigs& {
    return db.ClientData().TryEmplace<AttachedConfigs>(kAttachedConfigs).first;
  }

  [[nodiscard]] auto SchemaOf(sqlextpp::Sqlite3 db,
                              const tables::Config::Ids& ids) -> std::string {
    Refresh(db);
    if (!HoldersStillHold(db, ids)) {
      Reload(db);
    }

    auto schemas = Holders(ids);
    if (schemas.empty()) {
      throw MissingConfig{ids};
    }

    if (schemas.size() > 1) {
      throw AmbiguousConfig{ids, schemas};
    }

    return std::move(schemas.front());
  }

 private:
  struct Attachment {
    std::string Schema;
    std::string File;
    unsigned int DataVersion;
    std::vector<tables::Config::Ids> Keys;

    [[nodiscard]] auto Holds(const tables::Config::Ids& ids) const -> bool {
      return std::ranges::contains(Keys, ids);
    }
  };

  [[nodiscard]] static auto Load(sqlextpp::Sqlite3 db,
                                 const sqlextpp::Database& database)
      -> Attachment {
    std::string schema{database.Name};
    auto keys = tables::Config{db, sqlextpp::Identifier{schema}}.Keys();
    return {
        .Schema = std::move(schema),
        .File = std::string{database.File},
        .DataVersion = database.DataVersion,
        .Keys = std::move(keys),
    };
  }

  [[nodiscard]] auto Holders(const tables::Config::Ids& ids) const
      -> std::vector<std::string> {
    return attachments_ |
           std::views::filter([&ids](const Attachment& attachment) -> bool {
             return attachment.Holds(ids);
           }) |
           std::views::transform(&Attachment::Schema) |
           std::ranges::to<std::vector>();
  }

  [[nodiscard]] auto HoldersStillHold(sqlextpp::Sqlite3 db,
                                      const tables::Config::Ids& ids) const
      -> bool {
    const auto holds = [db, &ids](const std::string& schema) -> bool {
      return schema == kMain ||
             tables::Config{db, sqlextpp::Identifier{schema}}.Uid(ids.Id) ==
                 ids.Uid;
    };

    const auto holders = Holders(ids);
    return !holders.empty() && std::ranges::all_of(holders, holds);
  }

  void Refresh(sqlextpp::Sqlite3 db) {
    const bool attached = HasAttachments(db);
    const auto current = [attached](const sqlextpp::Database& database,
                                    const Attachment& attachment) -> bool {
      return database.Name == attachment.Schema &&
             database.File == attachment.File &&
             (!attached || database.DataVersion == attachment.DataVersion) &&
             !IsUnnamed(database);
    };

    if (std::ranges::equal(db.Databases(), attachments_, current)) {
      return;
    }

    attachments_ =
        db.Databases() |
        std::views::transform(
            [this, db,
             &current](const sqlextpp::Database& database) -> Attachment {
              const auto cached = std::ranges::find_if(
                  attachments_,
                  [&database, &current](const Attachment& attachment) -> bool {
                    return current(database, attachment);
                  });
              return cached == attachments_.end() ? Load(db, database)
                                                  : *cached;
            }) |
        std::ranges::to<std::vector>();
  }

  void Reload(sqlextpp::Sqlite3 db) {
    attachments_ = db.Databases() |
                   std::views::transform(
                       [db](const sqlextpp::Database& database) -> Attachment {
                         return Load(db, database);
                       }) |
                   std::ranges::to<std::vector>();
  }

  std::vector<Attachment> attachments_;
};

class Source {
 public:
  Source(sqlextpp::Sqlite3 db, const tables::Config::Ids& ids) : ids_(ids) {
    const std::string schema = AttachedConfigs::Of(db).SchemaOf(db, ids);
    if (schema == kMain) {
      cache_ = ChunkCache::Of(db, ids.Id);
      return;
    }

    owned_ =
        std::make_unique<ChunkCache>(db, sqlextpp::Identifier{schema}, ids.Id);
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

template <typename Lookup>
[[nodiscard]] auto ReadPacked(sqlextpp::Value inlineColumn,
                              const std::optional<sqlextpp::AnyValue>& group,
                              const std::optional<sqlextpp::AnyValue>& ord,
                              Lookup lookup) -> Read::Result {
  if (inlineColumn.Class() != sqlextpp::StorageClass::kBlob ||
      !inlineColumn.As<std::span<const std::byte>>().empty()) {
    return inlineColumn;
  }

  const auto* const order = ord ? std::get_if<std::int64_t>(&*ord) : nullptr;
  if (!group || order == nullptr) {
    return inlineColumn;
  }

  const auto row = lookup(*group, *order);
  if (!row) {
    return inlineColumn;
  }

  return Read::Result{*row};
}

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

  const tables::Config::Ids ids{.Id = ConfigId{configId}, .Uid = uid};
  return ReadPacked(
      inlineColumn, group, ord,
      [&ctx, &ids](const sqlextpp::AnyValue& grp,
                   std::int64_t order) -> std::optional<Chunk::Row> {
        if (!HasAttachments(ctx.Db())) {
          const auto cache = ChunkCache::Of(ctx.Db(), ids.Id);
          if (!cache) {
            return std::nullopt;
          }

          if (cache.value().ConfigUid() == ids.Uid) {
            return cache.value().Find(grp, order);
          }
        }

        return ctx.AuxData()
            .TryEmplace<Source, kUidArgument>(ctx.Db(), ids)
            .first.Find(ids, grp, order);
      });
}

}  // namespace smolqlite::fxns::priv
