#include "service.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <ratio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "column.hpp"
#include "smolqlite/chunk_cache.hpp"
#include "smolqlite/packer.hpp"
#include "smolqlite/seen_writes.hpp"
#include "smolqlite/tables/checkpoints.hpp"
#include "smolqlite/tables/chunks.hpp"
#include "smolqlite/tables/config.hpp"
#include "smolqlite/tables/merged.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/client_data.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/db_config.hpp"
#include "sqlextpp/sql3/db_config_override_scope.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/transaction.hpp"
#include "sqlextpp/utils.hpp"

namespace smolqlite::fxns {

namespace {

constexpr auto kSettledTables = "smolqlite_settled_tables";

struct SettledTables {
  std::optional<SeenWrites> At;
  std::unordered_map<std::int64_t, sqlextpp::OwnedValue> PackedThrough;
};

constexpr auto kRenamedTables = "smolqlite_renamed_tables";

[[nodiscard]] auto NamesExist(sqlextpp::Sqlite3 db,
                              const tables::Merged::Names& names) -> bool {
  return db.HasColumn(names.Table, names.Inline) &&
         db.HasColumn(names.Table, names.Group) &&
         db.HasColumn(names.Table, names.Order);
}

class RenamedTables {
 public:
  [[nodiscard]] auto Find(sqlextpp::Sqlite3 db, std::int64_t configId,
                          tables::Merged::Names stored)
      -> std::optional<tables::Merged::Names> {
    if (NamesExist(db, stored)) {
      return stored;
    }

    if (const auto cached = names_.find(configId);
        cached != names_.end() && NamesExist(db, cached->second)) {
      return cached->second;
    }

    auto current =
        tables::Merged::CurrentNames(db, configId, std::move(stored));
    if (!NamesExist(db, current)) {
      return std::nullopt;
    }

    return names_.insert_or_assign(configId, std::move(current)).first->second;
  }

 private:
  std::unordered_map<std::int64_t, tables::Merged::Names> names_;
};

[[nodiscard]] auto CounterColumn(const tables::Merged::Names& names,
                                 const MergeColumn::Options& options)
    -> const sqlextpp::Identifier& {
  if (sqlextpp::EqualsNoCase(options.Counter, options.Group)) {
    return names.Group;
  }

  if (sqlextpp::EqualsNoCase(options.Counter, options.Order)) {
    return names.Order;
  }

  return options.Counter;
}

}  // namespace

void Service::operator()(sqlextpp::Context& ctx,
                         std::uint16_t timeoutMs) const {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};

  auto db = ctx.Db();
  if (const auto writer = db.ActiveWriter()) {
    throw sqlextpp::exception::WriteInProgress{kName, *writer};
  }

  const tables::Config config{db};
  if (!config.Exists()) {
    return;
  }

  const auto encoding = db.Encoding();
  const auto now = std::chrono::floor<std::chrono::milliseconds>(
      std::chrono::system_clock::now());

  const sqlextpp::DbConfigOverrideScope triggers{
      db, sqlextpp::db_config::kEnableTrigger, false};
  sqlextpp::Transaction transaction{db};

  const auto entries = config.All();
  auto& settled =
      db.ClientData().TryEmplace<SettledTables>(kSettledTables).first;
  auto& renamed =
      db.ClientData().TryEmplace<RenamedTables>(kRenamedTables).first;
  const bool unchanged = settled.At == SeenWrites::Of(db);
  std::unordered_map<std::int64_t, sqlextpp::OwnedValue> packed_through;
  for (const auto& entry : entries) {
    const auto options = MergeColumn::Options::FromJson(entry.Options);
    const auto names =
        renamed.Find(db, entry.Id,
                     {
                         .Table = entry.Table,
                         .Inline = tables::Merged::InlineColumn(entry.Column),
                         .Group = options.Group,
                         .Order = options.Order,
                     });
    if (!names) {
      continue;
    }

    const auto& counter = CounterColumn(*names, options);
    if (!db.HasColumn(names->Table, counter)) {
      continue;
    }

    const auto& tier = options.Tiers.front();
    tables::Checkpoints checkpoints{db, entry.Id};
    if (const auto packed = settled.PackedThrough.find(entry.Id);
        unchanged && packed != settled.PackedThrough.end() &&
        checkpoints.CounterAt(now - tier.IdleTime) == packed->second) {
      packed_through.insert(*packed);
      continue;
    }

    checkpoints.Record(now, names->Table, counter);
    checkpoints.Prune(now - options.Tiers.back().IdleTime);

    const auto idle_counter = checkpoints.CounterAt(now - tier.IdleTime);
    if (!idle_counter) {
      continue;
    }

    Packer packer{
        tables::Merged{
            db,
            entry.Id,
            names->Table,
            {
                .Inline = names->Inline,
                .Group = names->Group,
                .Order = names->Order,
                .Counter = counter,
            },
        },
        tables::Chunks{db, entry.Id},
        ChunkCache::Of(db, entry.Id),
        {
            .ChunkSizeBytes = tier.ChunkSizeBytes,
            .Level = tier.Level,
            .Deadline = deadline,
            .Encoding = encoding,
        },
    };
    if (packer.PackIdleGroups(idle_counter->View()) ==
        Packer::Pass::kFinished) {
      packed_through.emplace(entry.Id, *idle_counter);
    }
  }

  std::move(transaction).Commit();
  if (db.IsAutocommit()) {
    settled = {
        .At = SeenWrites::Of(db),
        .PackedThrough = std::move(packed_through),
    };
  }
}

}  // namespace smolqlite::fxns
