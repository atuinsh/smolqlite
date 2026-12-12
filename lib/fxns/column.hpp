#ifndef SMOLQLITE_FXNS_COLUMN_HPP
#define SMOLQLITE_FXNS_COLUMN_HPP

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/schema.hpp"

namespace sqlextpp {
struct Context;
}  // namespace sqlextpp

namespace smolqlite::fxns {

struct UnsupportedTable final : public sqlextpp::exception::Base {
  template <typename... Args>
  [[nodiscard]] constexpr UnsupportedTable(std::string_view table,
                                           std::format_string<Args...> reason,
                                           Args&&... args)
      : sqlextpp::exception::Base(
            std::format("cannot merge a column of {}: {}", table,
                        std::format(reason, std::forward<Args>(args)...))) {}

  template <typename... Args>
  [[nodiscard]] constexpr UnsupportedTable(const sqlextpp::TableSchema& table,
                                           std::format_string<Args...> reason,
                                           Args&&... args)
      : UnsupportedTable(std::string_view{table.Name}, reason,
                         std::forward<Args>(args)...) {}
};

struct TriggersNotEnabled final : public sqlextpp::exception::Base {
  [[nodiscard]] constexpr TriggersNotEnabled()
      : sqlextpp::exception::Base(
            "SQLITE_DBCONFIG_ENABLE_TRIGGER is not "
            "enabled on this database. cannot proceed.") {}
};

struct MergeColumn {
  constexpr static sqlextpp::FunctionFlags kFunctionFlags = {
      .Deterministic = false,
      .Innocuous = false,
      .DirectOnly = true,
  };

  struct Options {
    struct Tier {
      static constexpr std::size_t kMinSizeBytes = 4UZ * 1024;
      static constexpr std::size_t kMaxSizeBytes = 64UZ * 1024 * 1024;
      static constexpr int kMinLevel = 1;
      static constexpr int kMaxLevel = 22;

      /// Time since the group's newest row.
      ///
      /// The layer will store data that has been idle for at least this much
      /// time.
      std::chrono::milliseconds IdleTime;
      std::size_t ChunkSizeBytes; /*!< The target size of the merged chunk. */
      std::int8_t Level;          /*!< Compression level. */

      [[nodiscard]] friend constexpr auto operator==(const Tier&, const Tier&)
          -> bool = default;
    };

    static constexpr std::size_t kMaxTiers = 8;

    static constexpr std::string_view kDefaultCounter = "rowid";

    static constexpr std::size_t kDefaultCacheSizeBytes = 4UZ * 1024 * 1024;

    static constexpr std::array kDefaultTiers = {
        Tier{
            .IdleTime = std::chrono::days{1},
            .ChunkSizeBytes = 256UZ * 1024,
            .Level = 3,
        },
        Tier{
            .IdleTime = std::chrono::days{7},
            .ChunkSizeBytes = 1024UZ * 1024,
            .Level = 9,
        },
    };

    /// Column name for sharing chunks.
    ///
    /// Rows are merged in chunks only if the group field is identical. In
    /// other words, no two rows will get merged into the same chunk unless
    /// they share the value of this column.
    sqlextpp::Identifier Group;

    /// Column that sorts rows within a group.
    ///
    /// `(Group, Order)` must be `UNIQUE NOT NULL`.
    sqlextpp::Identifier Order;

    /// A monotonically increasing column in the table.
    ///
    /// You must provide this value for tables `WITHOUT ROWID`.
    sqlextpp::Identifier Counter{std::string{kDefaultCounter}};

    /// The different storage tiers.
    std::vector<Tier> Tiers = std::ranges::to<std::vector>(kDefaultTiers);

    std::size_t CacheSizeBytes = kDefaultCacheSizeBytes;

    /// Parse the options from a JSON.
    static auto FromJson(std::string_view json) -> Options;

    [[nodiscard]] auto ToJson() const -> std::string;

    [[nodiscard]] friend auto operator==(const Options&, const Options&)
        -> bool = default;
  };

  constexpr static auto kName = "smolqlite_column";

  void operator()(sqlextpp::Context& ctx, std::string_view table,
                  std::string_view column, std::string_view options_json) const;
};

}  // namespace smolqlite::fxns

#endif  // SMOLQLITE_FXNS_COLUMN_HPP
