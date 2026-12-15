#ifndef SMOLQLITE_SQLUTILS_DB_HPP
#define SMOLQLITE_SQLUTILS_DB_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "smolqlite/fxns/column.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/testing/db.hpp"

namespace smolqlite::sqlutils {

class Db final : public sqlextpp::testing::Db {
 public:
  using Tier = smolqlite::Tier;

  static constexpr std::string_view kSameBody =
      "typeof(actual.body) = typeof(expected.body) "
      "AND actual.body IS expected.body";

  Db();

  explicit Db(const char* filename);

  void LoadExtension() const;

  void CreateTable(std::string_view table) const;

  void Merge(std::string_view table, std::vector<Tier> tiers) const;

  void Merge(std::string_view table,
             const fxns::MergeColumn::Options& options) const;

  void Service() const;

  [[nodiscard]] auto Int(std::string_view sql) const -> std::int64_t;

  [[nodiscard]] auto Mismatches(std::string_view expected,
                                std::string_view actual,
                                std::string_view same = kSameBody) const
      -> std::optional<std::string>;
};

}  // namespace smolqlite::sqlutils

#endif
