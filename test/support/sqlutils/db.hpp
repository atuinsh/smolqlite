#ifndef SMOLQLITE_SQLUTILS_DB_HPP
#define SMOLQLITE_SQLUTILS_DB_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "smolqlite/fxns/column.hpp"
#include "sqlextpp/testing/db.hpp"

namespace smolqlite::sqlutils {

/// An in-memory database with the built extension and the functions of this
/// library, such as `zstd`.
///
/// Its tables have the columns `(grp, ord, body)`, as `CreateTable` makes them.
class Db final : public sqlextpp::testing::Db {
 public:
  using Tier = fxns::MergeColumn::Options::Tier;

  static constexpr std::string_view kSameBody =
      "typeof(actual.body) = typeof(expected.body) "
      "AND actual.body IS expected.body";

  Db();

  /// Load the extension at `$SMOLQLITE_EXTENSION`, as the constructor does.
  void LoadExtension() const;

  void CreateTable(std::string_view table) const;

  /// Merge the `body` of `table`, which then stores it in `body_inline`.
  void Merge(std::string_view table, std::vector<Tier> tiers) const;

  void Service() const;

  /// The integer that the query `sql` selects.
  [[nodiscard]] auto Int(std::string_view sql) const -> std::int64_t;

  /// The first few rows, such as `idle/7 idle/8`, that only one table has or for
  /// which `same` is not true, if any.
  [[nodiscard]] auto Mismatches(std::string_view expected,
                                std::string_view actual,
                                std::string_view same = kSameBody) const
      -> std::optional<std::string>;
};

}  // namespace smolqlite::sqlutils

#endif  // SMOLQLITE_SQLUTILS_DB_HPP
