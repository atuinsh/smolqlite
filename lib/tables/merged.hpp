#ifndef SMOLQLITE_TABLES_MERGED_HPP
#define SMOLQLITE_TABLES_MERGED_HPP

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "checkpoints.hpp"
#include "chunks.hpp"
#include "loose.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sweep.hpp"

namespace smolqlite {
class ConfigId;
struct TierId;
}  // namespace smolqlite

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite::tables {

class Merged {
 public:
  static constexpr std::string_view kPackedMarker = "x''";

  static constexpr std::int64_t kEveryOrder =
      std::numeric_limits<std::int64_t>::max();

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

  struct IdleGroup {
    sqlextpp::AnyValue Group;
    /// The rows before this order were tried already and stay loose.
    std::int64_t FromOrder;
  };

  struct InlineRow {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::optional<std::span<const std::byte>> Bytes;
  };

  /// A chunk, and how many of the rows in its order range are still packed.
  struct Census {
    std::int64_t ChunkId;
    sqlextpp::AnyValue Group;
    std::optional<std::int64_t> RowCount;
    std::int64_t Packed;

    /// Whether the chunk may hold a row that is gone from the table.
    [[nodiscard]] auto Lost() const -> bool {
      return Packed != RowCount.value_or(Packed) || Packed == 0;
    }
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
      -> sqlextpp::Select<IdleGroup>;

  [[nodiscard]] auto IdleGroupsInTier(
      TierId tier, const Checkpoints::Checkpoint& cutoff) const
      -> sqlextpp::Select<sqlextpp::AnyValue>;

  [[nodiscard]] auto Empty() const -> bool;

  /// Count the packed rows of each chunk in the round, in the order of ids.
  [[nodiscard]] auto CensusOf(const Sweep::Round& round) const
      -> sqlextpp::Select<Census>;

  /// Let the next passes try every loose row again.
  void ForgetTried() const { loose_.Clear(); }

  class Writer {
   public:
    explicit Writer(const Merged& table);

    [[nodiscard]] auto InlineRows(const IdleGroup& idle)
        -> sqlextpp::Select<InlineRow>::Rows;

    void MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders);

    /// Leave the group's loose rows alone until the group changes. Rows after
    /// `throughOrder` are still due.
    void MarkTried(const sqlextpp::AnyValue& group, std::int64_t throughOrder);

   private:
    // IWYU pragma: no_forward_declare smolqlite::tables::Merged::Writer::RowMarker
    struct RowMarker {
      explicit RowMarker(const Merged& table);

      sqlextpp::Query Update;
    };

    // IWYU pragma: no_forward_declare smolqlite::tables::Merged::Writer::TriedMarker
    struct TriedMarker {
      explicit TriedMarker(const Merged& table);

      sqlextpp::Query Upsert;
    };

    const Merged& table_;
    sqlextpp::Query inline_rows_;
    sqlextpp::Query mark_packed_;
    std::optional<RowMarker> row_marker_;
    std::optional<TriedMarker> tried_marker_;
  };

  class Rewriter {
   public:
    explicit Rewriter(const Merged& table);

    [[nodiscard]] auto PackedOrders(const sqlextpp::AnyValue& group,
                                    Chunks::Range orders)
        -> sqlextpp::Select<std::int64_t>::Rows;

   private:
    sqlextpp::Query packed_orders_;
  };

 private:
  sqlextpp::Sqlite3 db_;
  Loose loose_;
  bool tracks_loose_;
  std::string idle_groups_sql_;
  std::string idle_groups_in_tier_sql_;
  std::string packed_orders_sql_;
  std::string any_sql_;
  std::string census_sql_;
  std::string inline_rows_sql_;
  std::string mark_packed_sql_;
  std::string mark_row_packed_sql_;
  std::string mark_tried_sql_;
  std::string forget_tried_sql_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_MERGED_HPP
