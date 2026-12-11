#include "dictionaries.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "../buffer.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kCreateSql = R"(
CREATE TABLE IF NOT EXISTS main.{0}(
  id INTEGER PRIMARY KEY,
  data BLOB NOT NULL))";

constexpr std::string_view kFindSql = "SELECT data FROM main.{0} WHERE id = ?1";

constexpr std::string_view kTrainedSql = "SELECT data FROM main.{0} LIMIT 1";

constexpr std::string_view kInsertSql =
    "INSERT INTO main.{0}(id, data) VALUES (?1, ?2)";

[[nodiscard]] auto FirstBlob(sqlextpp::Cursor found)
    -> std::optional<ByteBuffer> {
  if (!found.Step()) {
    return std::nullopt;
  }

  return found.Blob(0).transform(
      [](std::span<const std::byte> data) -> ByteBuffer {
        return {data.begin(), data.end()};
      });
}

}  // namespace

Dictionaries::Dictionaries(sqlextpp::Sqlite3 db, std::int64_t configId)
    : db_(db), config_id_(configId) {}

void Dictionaries::Create() {
  db_.Exec(std::format(kCreateSql, Name()).c_str());
}

auto Dictionaries::Name() const -> std::string {
  return std::format("_smolqlite_{}_dictionaries", config_id_);
}

auto Dictionaries::Find(std::uint32_t dictionaryId) const
    -> std::optional<ByteBuffer> {
  auto find = db_.Prepare(std::format(kFindSql, Name()));
  return FirstBlob(find.Open(std::int64_t{dictionaryId}));
}

auto Dictionaries::Trained() const -> std::optional<ByteBuffer> {
  auto trained = db_.Prepare(std::format(kTrainedSql, Name()));
  return FirstBlob(trained.Open());
}

void Dictionaries::Insert(std::uint32_t dictionaryId,
                          std::span<const std::byte> data) {
  auto insert = db_.Prepare(std::format(kInsertSql, Name()));
  insert.Open(std::int64_t{dictionaryId}, data).Exec();
}

}  // namespace smolqlite::tables
