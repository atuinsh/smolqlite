#ifndef SMOLQLITE_FXNS_COLUMN_HPP
#define SMOLQLITE_FXNS_COLUMN_HPP

#include <chrono>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>
#include "sqlextpp/exception.hpp"
#include "sqlextpp/functions.hpp"

namespace smolqlite::fxns {

struct WriteInProgress final : public sqlextpp::exception::Base {
  [[nodiscard]] constexpr explicit WriteInProgress(std::string_view sql)
      : sqlextpp::exception::Base(
            std::format("cannot invoke merge_column while a write is in "
                        "progress ({}); call it "
                        "from its own SELECT",
                        sql)) {}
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
    };

    static constexpr std::size_t kMaxTiers = 8;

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
    std::string Group;

    /// Column that sorts rows within a group.
    ///
    /// `(Group, Order)` must be `UNIQUE NOT NULL`.
    std::string Order;

    /// A monotonically increasing column in the table.
    ///
    /// You must provide this value for tables `WITHOUT ROWID`.
    std::string Counter = "rowid";

    /// The different storage tiers.
    std::vector<Tier> Tiers = std::ranges::to<std::vector>(kDefaultTiers);

    /// Parse the options from a JSON.
    static auto FromJson(std::string_view json) -> Options;
  };

  constexpr static auto kName = "smolqlite_column";

  auto operator()(sqlextpp::Context& ctx, std::string_view table,
                  std::string_view column, std::string_view options_json) const
      -> std::string_view;
};

}  // namespace smolqlite::fxns

#endif  // SMOLQLITE_FXNS_COLUMN_HPP
