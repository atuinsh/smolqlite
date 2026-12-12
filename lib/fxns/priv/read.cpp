#include "read.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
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

constexpr auto kAttachedConfigs = "smolqlite_attached_configs";

constexpr std::string_view kMain = "main";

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

struct LegacyReadOutsideMain final : public sqlextpp::exception::Base {
  [[nodiscard]] LegacyReadOutsideMain(std::int64_t configId, std::int64_t uid)
      : sqlextpp::exception::Base(std::format(
            "this merged table predates uids, so it reads _smolqlite_config "
            "id {} from main, but main's has uid {} and belongs to another "
            "table; open the table's database as main to read it",
            configId, uid)) {}
};

class AttachedConfigs {
 public:
  [[nodiscard]] static auto Of(sqlextpp::Sqlite3 db) -> AttachedConfigs& {
    return db.ClientData().TryEmplace<AttachedConfigs>(kAttachedConfigs).first;
  }

  [[nodiscard]] auto SchemaOf(sqlextpp::Sqlite3 db,
                              const tables::Config::Ids& ids) -> std::string {
    if (!IsCurrent(db, ids)) {
      Rebuild(db);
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
  };

  struct AttachedConfig {
    std::string Schema;
    tables::Config::Ids Ids;
  };

  [[nodiscard]] auto Holders(const tables::Config::Ids& ids) const
      -> std::vector<std::string> {
    return configs_ |
           std::views::filter([&ids](const AttachedConfig& config) -> bool {
             return config.Ids == ids;
           }) |
           std::views::transform(&AttachedConfig::Schema) |
           std::ranges::to<std::vector>();
  }

  [[nodiscard]] auto IsCurrent(sqlextpp::Sqlite3 db,
                               const tables::Config::Ids& ids) const -> bool {
    if (!Matches(db)) {
      return false;
    }

    const auto holds = [db, &ids](const std::string& schema) -> bool {
      return schema == kMain ||
             tables::Config{db, sqlextpp::Identifier{schema}}.Uid(ids.Id) ==
                 ids.Uid;
    };

    const auto holders = Holders(ids);
    return !holders.empty() && std::ranges::all_of(holders, holds);
  }

  [[nodiscard]] auto Matches(sqlextpp::Sqlite3 db) const -> bool {
    return std::ranges::equal(db.Databases(), attachments_,
                              [](const sqlextpp::Database& database,
                                 const Attachment& attachment) -> bool {
                                return database.Name == attachment.Schema &&
                                       database.File == attachment.File;
                              });
  }

  void Rebuild(sqlextpp::Sqlite3 db) {
    auto attachments =
        db.Databases() |
        std::views::transform(
            [](const sqlextpp::Database& database) -> Attachment {
              return {
                  .Schema = std::string{database.Name},
                  .File = std::string{database.File},
              };
            }) |
        std::ranges::to<std::vector>();

    const auto configs_in =
        [db](const Attachment& attachment) -> std::vector<AttachedConfig> {
      return tables::Config{db, sqlextpp::Identifier{attachment.Schema}}
                 .Uids() |
             std::views::transform([&attachment](const tables::Config::Ids& ids)
                                       -> AttachedConfig {
               return {.Schema = attachment.Schema, .Ids = ids};
             }) |
             std::ranges::to<std::vector>();
    };

    configs_ = attachments | std::views::transform(configs_in) |
               std::views::join | std::ranges::to<std::vector>();
    attachments_ = std::move(attachments);
  }

  std::vector<Attachment> attachments_;
  std::vector<AttachedConfig> configs_;
};

class Source {
 public:
  Source(sqlextpp::Sqlite3 db, const tables::Config::Ids& ids) : ids_(ids) {
    const std::string schema = AttachedConfigs::Of(db).SchemaOf(db, ids);
    if (schema == kMain) {
      cache_ = &ChunkCache::Of(db, ids.Id);
      return;
    }

    owned_ =
        std::make_unique<ChunkCache>(db, sqlextpp::Identifier{schema}, ids.Id);
    cache_ = owned_.get();
  }

  [[nodiscard]] auto Find(const tables::Config::Ids& ids,
                          const sqlextpp::AnyValue& group, std::int64_t ord)
      -> std::optional<Chunk::Row> {
    if (ids != ids_) {
      throw MissingConfig{ids};
    }

    return cache_->Find(group, ord);
  }

 private:
  tables::Config::Ids ids_;
  std::unique_ptr<ChunkCache> owned_;
  ChunkCache* cache_ = nullptr;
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
  const tables::Config::Ids ids{.Id = configId, .Uid = uid};
  return ReadPacked(
      inlineColumn, group, ord,
      [&ctx, &ids](const sqlextpp::AnyValue& grp,
                   std::int64_t order) -> std::optional<Chunk::Row> {
        return ctx.AuxData()
            .TryEmplace<Source, kUidArgument>(ctx.Db(), ids)
            .first.Find(ids, grp, order);
      });
}

auto LegacyRead::operator()(sqlextpp::Context& ctx, std::int64_t configId,
                            sqlextpp::Value inlineColumn,
                            std::optional<sqlextpp::AnyValue> group,
                            std::optional<sqlextpp::AnyValue> ord) const
    -> Read::Result {
  return ReadPacked(
      inlineColumn, group, ord,
      [&ctx, configId](const sqlextpp::AnyValue& grp,
                       std::int64_t order) -> std::optional<Chunk::Row> {
        auto& cache = ChunkCache::Of(ctx.Db(), configId);
        if (const auto uid = cache.ConfigUid()) {
          throw LegacyReadOutsideMain{configId, *uid};
        }

        return cache.Find(grp, order);
      });
}

}  // namespace smolqlite::fxns::priv
