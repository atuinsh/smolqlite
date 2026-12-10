#ifndef SQLEXTPP_SQL3_SELECT_HPP
#define SQLEXTPP_SQL3_SELECT_HPP

#include <ranges>
#include <string_view>

#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

template <typename T>
class Select {
 public:
  using Projection = auto (*)(const Query&) -> T;

  template <typename... Ts>
  [[nodiscard]] Select(Sqlite3 db, std::string_view sql, Projection projection,
                       const Ts&... values)
      : query_(db.Prepare(sql)), rows_(query_.Rows(), projection) {
    query_.Bind(values...);
  }

  Select(const Select&) = delete;
  Select(Select&&) = delete;
  auto operator=(const Select&) -> Select& = delete;
  auto operator=(Select&&) -> Select& = delete;
  ~Select() = default;

  [[nodiscard]] auto begin() { return rows_.begin(); }

  [[nodiscard]] auto end() { return rows_.end(); }

 private:
  Query query_;
  std::ranges::transform_view<Rows, Projection> rows_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_SELECT_HPP
