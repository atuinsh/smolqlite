#ifndef SMOLQLITE_TABLES_MERGED_HPP
#define SMOLQLITE_TABLES_MERGED_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "chunks.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/owned_value.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite {
class ConfigId;
}  // namespace smolqlite

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite::tables {

class Merged {
 public:
  static constexpr std::string_view kPackedMarker = "x''";

  struct Names {
    sqlextpp::Identifier Table;
    sqlextpp::Identifier Column;
    sqlextpp::Identifier Inline;
    sqlextpp::Identifier Group;
    sqlextpp::Identifier Order;
    sqlextpp::Identifier Counter;

    [[nodiscard]] friend auto operator==(const Names&, const Names&)
        -> bool = default;
  };

  struct Idle {
    std::chrono::sys_time<std::chrono::milliseconds> Since;
    sqlextpp::AnyValue Counter;
  };

  struct InlineRow {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::optional<std::span<const std::byte>> Bytes;
  };

  Merged(sqlextpp::Sqlite3 db, ConfigId configId, const Names& names);

  [[nodiscard]] static auto InlineColumn(std::string_view column)
      -> sqlextpp::Identifier;

  [[nodiscard]] static auto PackablePredicate(
      const sqlextpp::Identifier& inlineColumn) -> std::string;

  static void CreateObjects(sqlextpp::Sqlite3 db, ConfigId configId,
                            const Names& names);

  [[nodiscard]] static auto HasObjects(sqlextpp::Sqlite3 db, ConfigId configId,
                                       const sqlextpp::Identifier& table)
      -> bool;

  [[nodiscard]] static auto CurrentNames(sqlextpp::Sqlite3 db,
                                         ConfigId configId, Names stored)
      -> Names;

  [[nodiscard]] auto IdleGroups(const sqlextpp::AnyValue& counter) const
      -> sqlextpp::Select<sqlextpp::AnyValue>;

  [[nodiscard]] auto IdleGroupsInTier(std::int64_t tier, const Idle& idle) const
      -> std::vector<sqlextpp::OwnedValue>;

  [[nodiscard]] auto PackedOrders(const sqlextpp::AnyValue& group) const
      -> std::vector<std::int64_t>;

  [[nodiscard]] auto InlineRows(const sqlextpp::AnyValue& group) const
      -> sqlextpp::Select<InlineRow>;

  void MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders);

 private:
  sqlextpp::Sqlite3 db_;
  std::string idle_groups_sql_;
  std::string idle_groups_in_tier_sql_;
  std::string packed_orders_sql_;
  std::string inline_rows_sql_;
  std::string mark_packed_sql_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_MERGED_HPP
