#ifndef SMOLQLITE_TABLES_MERGED_HPP
#define SMOLQLITE_TABLES_MERGED_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "chunks.hpp"
#include "loose.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/select.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {
enum class StorageClass : std::uint8_t;
}  // namespace sqlextpp

namespace smolqlite::tables {

class Merged {
 public:
  static constexpr std::string_view kPackedMarker = "x''";

  struct Columns {
    sqlextpp::Identifier Inline;
    sqlextpp::Identifier Group;
    sqlextpp::Identifier Order;
    sqlextpp::Identifier Counter;
  };

  struct IdleGroup {
    sqlextpp::AnyValue Group;
    std::int64_t FromOrder;
  };

  struct InlineRow {
    std::int64_t Order;
    sqlextpp::StorageClass Type;
    std::optional<std::span<const std::byte>> Bytes;
  };

  Merged(sqlextpp::Sqlite3 db, std::int64_t configId,
         const sqlextpp::Identifier& table, const Columns& columns);

  [[nodiscard]] static auto InlineColumn(std::string_view column)
      -> sqlextpp::Identifier;

  [[nodiscard]] static auto PackablePredicate(
      const sqlextpp::Identifier& inlineColumn) -> std::string;

  [[nodiscard]] auto IdleGroups(const sqlextpp::AnyValue& counter) const
      -> sqlextpp::Select<IdleGroup>;

  [[nodiscard]] auto InlineRows(const IdleGroup& group) const
      -> sqlextpp::Select<InlineRow>;

  void MarkPacked(const sqlextpp::AnyValue& group, Chunks::Range orders);

  void MarkTried(const sqlextpp::AnyValue& group, std::int64_t throughOrder);

 private:
  sqlextpp::Sqlite3 db_;
  Loose loose_;
  std::string idle_groups_sql_;
  std::string inline_rows_sql_;
  std::string mark_packed_sql_;
  std::string mark_tried_sql_;
  std::string forget_tried_sql_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_MERGED_HPP
