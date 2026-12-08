#ifndef SQLEXTPP_SQL3_QUERY_HPP
#define SQLEXTPP_SQL3_QUERY_HPP

#include <sqlite3ext.h>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

struct Query;

struct Rows : std::ranges::view_interface<Rows> {
  struct Iterator {
    using iterator_concept = std::input_iterator_tag;
    using value_type = Query;
    using difference_type = std::ptrdiff_t;

    constexpr Iterator() noexcept = default;

    [[nodiscard]] constexpr explicit Iterator(Query* query) noexcept
        : query_(query) {}

    [[nodiscard]] constexpr auto operator*() const noexcept -> const Query& {
      return *query_;
    }

    auto operator++() -> Iterator&;

    constexpr void operator++(int) { ++*this; }

    [[nodiscard]] constexpr auto operator==(std::default_sentinel_t /*end*/
    ) const noexcept -> bool {
      return query_ == nullptr;
    }

   private:
    Query* query_ = nullptr;
  };

  [[nodiscard]] constexpr explicit Rows(Query* query) noexcept
      : query_(query) {}

  [[nodiscard]] auto begin() -> Iterator;

  [[nodiscard]] constexpr auto end() const noexcept -> std::default_sentinel_t {
    return std::default_sentinel;
  }

 private:
  Query* query_;
};

struct Query {
  Query(const Query&) = delete;
  Query(Query&&) = delete;
  auto operator=(const Query&) -> Query& = delete;
  auto operator=(Query&&) -> Query& = delete;
  ~Query();

  /// Binds `values` to `?1`, `?2`, ... without copying them, so they must
  /// outlive the query or its next `Bind`.
  template <typename... Ts>
  auto Bind(const Ts&... values) -> Query& {
    Reset();
    [&]<std::size_t... Is>(std::index_sequence<Is...> /*indices*/) -> void {
      (BindText(static_cast<int>(Is + 1), values), ...);
    }(std::index_sequence_for<Ts...>{});
    return *this;
  }

  [[nodiscard]] auto Step() -> bool;

  /// Steps through the remaining rows, then resets the query and clears its
  /// bindings.
  [[nodiscard]] constexpr auto Rows() noexcept -> struct Rows {
    return sqlextpp::Rows{this};
  }

  [[nodiscard]] auto
  Text(int column) const -> std::optional<std::string_view>;

  [[nodiscard]] auto Int(int column) const noexcept -> std::int64_t;

 private:
  friend struct Sqlite3;
  friend struct Rows;

  Query(sqlite3* db, std::string_view sql);

  void Reset() noexcept;

  void BindText(int index, std::string_view text);

  sqlite3* db_;
  sqlite3_stmt* inner_ = nullptr;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_QUERY_HPP
