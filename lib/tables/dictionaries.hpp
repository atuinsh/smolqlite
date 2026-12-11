#ifndef SMOLQLITE_TABLES_DICTIONARIES_HPP
#define SMOLQLITE_TABLES_DICTIONARIES_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "../buffer.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Dictionaries {
 public:
  Dictionaries(sqlextpp::Sqlite3 db, std::int64_t configId);

  void Create();

  [[nodiscard]] auto Name() const -> std::string;

  [[nodiscard]] auto Find(std::uint32_t dictionaryId) const
      -> std::optional<ByteBuffer>;

  [[nodiscard]] auto Trained() const -> std::optional<ByteBuffer>;

  void Insert(std::uint32_t dictionaryId, std::span<const std::byte> data);

 private:
  sqlextpp::Sqlite3 db_;
  std::int64_t config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_DICTIONARIES_HPP
