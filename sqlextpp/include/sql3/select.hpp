#ifndef SQLEXTPP_SQL3_SELECT_HPP
#define SQLEXTPP_SQL3_SELECT_HPP

#include <ranges>
#include <string_view>
#include <utility>

#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

template <typename T>
class Select {
 public:
  using Projection = auto (*)(const Cursor&) -> T;
  using Rows = std::ranges::transform_view<Cursor, Projection>;

  template <Borrowable... Ts>
  [[nodiscard]] Select(Sqlite3 db, std::string_view sql, Projection projection,
                       Ts&&... values)
      : query_(db.Prepare(sql)),
        rows_(query_.Open(std::forward<Ts>(values)...), projection) {}

  Select(const Select&) = delete;
  Select(Select&&) = delete;
  auto operator=(const Select&) -> Select& = delete;
  auto operator=(Select&&) -> Select& = delete;
  ~Select() = default;

  [[nodiscard]] auto begin() { return rows_.begin(); }

  [[nodiscard]] auto end() { return rows_.end(); }

 private:
  Query query_;
  Rows rows_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_SELECT_HPP
