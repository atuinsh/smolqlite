#ifndef SMOLQLITE_TABLES_DICTIONARIES_HPP
#define SMOLQLITE_TABLES_DICTIONARIES_HPP

#include <optional>
#include <string>

#include "config.hpp"
#include "smolqlite/compressors/zstd_dictionary.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Dictionaries {
 public:
  Dictionaries(sqlextpp::Sqlite3 db, ConfigId configId)
      : db_(db), config_id_(configId) {}

  [[nodiscard]] auto Load() const -> std::optional<ZstdDictionary>;
  void Insert(const ZstdDictionary& dictionary);
  void Clear();

 private:
  [[nodiscard]] auto Name() const -> std::string;
  [[nodiscard]] auto Exists() const -> bool;

  sqlextpp::Sqlite3 db_;
  ConfigId config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_DICTIONARIES_HPP
