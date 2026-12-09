#ifndef SMOLQLITE_TABLES_CHUNKS_HPP
#define SMOLQLITE_TABLES_CHUNKS_HPP

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>

#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace smolqlite::tables {

class Chunks {
 public:
  struct Stored {
    std::int64_t Id;
    std::span<const std::byte> Data;
  };

  class Lookup {
   public:
    Lookup(const Lookup&) = delete;
    Lookup(Lookup&&) = delete;
    auto operator=(const Lookup&) -> Lookup& = delete;
    auto operator=(Lookup&&) -> Lookup& = delete;
    ~Lookup() = default;

    [[nodiscard]] auto begin() { return stored_.begin(); }

    [[nodiscard]] auto end() { return stored_.end(); }

   private:
    friend class Chunks;

    struct ToStored {
      [[nodiscard]] auto operator()(const sqlextpp::Query& row) const -> Stored;
    };

    Lookup(sqlextpp::Sqlite3 db, std::string_view sql,
           const sqlextpp::AnyValue& group, std::int64_t ord);

    sqlextpp::Query query_;
    std::ranges::transform_view<sqlextpp::Rows, ToStored> stored_;
  };

  Chunks(sqlextpp::Sqlite3 db, std::int64_t configId);

  [[nodiscard]] static auto Create(sqlextpp::Sqlite3 db, std::int64_t configId)
      -> Chunks;

  [[nodiscard]] auto Name() const -> std::string;

  [[nodiscard]] auto Covering(const sqlextpp::AnyValue& group,
                              std::int64_t ord) const -> Lookup;

 private:
  sqlextpp::Sqlite3 db_;
  std::int64_t config_id_;
};

}  // namespace smolqlite::tables

#endif  // SMOLQLITE_TABLES_CHUNKS_HPP
