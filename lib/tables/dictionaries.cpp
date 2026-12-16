#include "dictionaries.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>

#include "smolqlite/buffer.hpp"
#include "smolqlite/compressors/zstd.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "sqlextpp/sql3/query.hpp"

namespace smolqlite::tables {

namespace {

constexpr std::string_view kExistsSql =
    "SELECT 1 FROM main.sqlite_schema WHERE type = 'table' AND name = ?1";

constexpr std::string_view kCreateSql = R"(
CREATE TABLE IF NOT EXISTS main.{0}(
  id INTEGER PRIMARY KEY,
  data BLOB NOT NULL))";

constexpr std::string_view kLoadSql = "SELECT id, data FROM main.{0} LIMIT 1";

constexpr std::string_view kInsertSql =
    "INSERT INTO main.{0}(id, data) VALUES (?1, ?2)";

constexpr std::string_view kClearSql = "DELETE FROM main.{0}";

}  // namespace

auto Dictionaries::Name() const -> std::string {
  return std::format("_smolqlite_{}_dictionaries", config_id_);
}

auto Dictionaries::Exists() const -> bool {
  const auto name = Name();
  return db_.Prepare(kExistsSql).Open(name).Step();
}

auto Dictionaries::Load() const -> std::optional<ZstdDictionary> {
  if (!Exists()) {
    return std::nullopt;
  }

  const auto name = Name();
  auto load = db_.Prepare(std::format(kLoadSql, name));
  auto row = load.Open();
  if (!row.Step()) {
    return std::nullopt;
  }

  const auto data = row.Blob(1);
  if (!data) {
    throw ZstdError{std::format("missing dictionary data in {}", name)};
  }

  ZstdDictionary dictionary{std::ranges::to<ByteBuffer>(*data)};
  if (dictionary.Id().Value() != row.Int(0)) {
    throw ZstdError{std::format("dictionary id mismatch in {}", name)};
  }

  return dictionary;
}

void Dictionaries::Insert(const ZstdDictionary& dictionary) {
  const auto name = Name();
  db_.Exec(std::format(kCreateSql, name).c_str());

  auto insert = db_.Prepare(std::format(kInsertSql, name));
  const auto bytes = dictionary.Bytes();
  insert.Open(std::int64_t{dictionary.Id().Value()}, bytes).Exec();
}

void Dictionaries::Clear() {
  if (Exists()) {
    db_.Exec(std::format(kClearSql, Name()).c_str());
  }
}

}  // namespace smolqlite::tables
