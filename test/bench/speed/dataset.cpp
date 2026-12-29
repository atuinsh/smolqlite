#include "dataset.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

#include "smolqlite/tier.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlutils/db.hpp"

namespace smolqlite::bench {

namespace {

auto Owned(const std::optional<sqlextpp::AnyValue>& body)
    -> std::variant<std::string, std::vector<std::byte>> {
  if (!body) {
    throw std::logic_error{"a dataset row has a NULL body"};
  }
  if (const auto* const text = std::get_if<std::string_view>(&*body)) {
    return std::string{*text};
  }
  if (const auto* const blob =
          std::get_if<std::span<const std::byte>>(&*body)) {
    return std::vector<std::byte>{blob->begin(), blob->end()};
  }
  throw std::logic_error{"a dataset row has a numeric body"};
}

}  // namespace

Dataset::Dataset(const Source& source, const sqlutils::Db::Tier& tier) {
  const char* const path = std::getenv(std::string{source.Variable}.c_str());
  if (path == nullptr) {
    throw std::runtime_error{std::format(
        "{} is not set; run the target through buck2", source.Variable)};
  }

  Prepare("ATTACH ?1 AS dataset").Open(path).Exec();
  for (const Table& table : kTables) {
    db_.CreateTable(table.Name);
    db_.Exec(std::format("INSERT INTO {} SELECT grp, ord, body FROM "
                         "dataset.entries ORDER BY grp, ord",
                         table.Name)
                 .c_str());
  }
  db_.Exec("DETACH dataset");
  db_.Merge("smolqlite", {tier});

  middle_group_ = db_.Int(
      "SELECT grp FROM plain GROUP BY grp ORDER BY grp LIMIT 1 "
      "OFFSET (SELECT count(DISTINCT grp) FROM plain) / 2");
  auto middle_ord = Prepare(
      "SELECT ord FROM plain WHERE grp = ?1 ORDER BY ord LIMIT 1 "
      "OFFSET (SELECT count(*) FROM plain WHERE grp = ?1) / 2");
  auto found = middle_ord.Open(middle_group_);
  if (!found.Step()) {
    throw std::logic_error{"the middle group has no rows"};
  }
  middle_ord_ = found.Int(0);
}

auto Dataset::Packed(const Source& source, const sqlutils::Db::Tier& tier)
    -> const Dataset& {
  using Key = std::tuple<std::string_view, std::size_t, std::int8_t>;
  static std::map<Key, std::unique_ptr<const Dataset>> datasets;

  auto& dataset = datasets[{source.Name, tier.ChunkSizeBytes(), tier.Level()}];
  if (dataset) {
    return *dataset;
  }

  dataset = std::make_unique<const Dataset>(source, tier);
  dataset->Pack();
  if (dataset->PackAgain() != 0) {
    throw std::logic_error{"smolqlite_service left rows a second pass packed"};
  }
  if (const auto mismatch = dataset->Mismatches()) {
    throw std::logic_error{*mismatch};
  }
  return *dataset;
}

void Dataset::Pack() const {
  db_.Service();
}

auto Dataset::Connection() const -> sqlextpp::Sqlite3 {
  return sqlextpp::Sqlite3{db_.Get()};
}

auto Dataset::Prepare(std::string_view sql) const -> sqlextpp::Query {
  return Connection().Prepare(sql);
}

auto Dataset::Rows(std::int64_t grp) const -> std::vector<Row> {
  auto query =
      Prepare("SELECT ord, body FROM plain WHERE grp = ?1 ORDER BY ord");
  std::vector<Row> rows;
  for (const auto& row : query.Open(grp)) {
    rows.push_back({.Ord = row.Int(0), .Body = Owned(row.Any(1))});
  }
  return rows;
}

auto Dataset::Unpacked() const -> std::int64_t {
  return db_.Int("SELECT count(*) FROM smolqlite WHERE body_inline IS NOT x''");
}

auto Dataset::PackAgain() const -> std::int64_t {
  const std::int64_t unpacked = Unpacked();
  Pack();
  return unpacked - Unpacked();
}

auto Dataset::Mismatches() const -> std::optional<std::string> {
  return db_.Mismatches("plain", "smolqlite");
}

auto Dataset::MiddleGroup() const noexcept -> std::int64_t {
  return middle_group_;
}

auto Dataset::MiddleOrd() const noexcept -> std::int64_t {
  return middle_ord_;
}

}  // namespace smolqlite::bench
