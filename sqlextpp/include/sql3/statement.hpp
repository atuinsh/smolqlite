#ifndef SQLEXTPP_SQL3_STATEMENT_HPP
#define SQLEXTPP_SQL3_STATEMENT_HPP

#include <sqlite3ext.h>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <string_view>

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

struct Statement {
  [[nodiscard]] constexpr explicit Statement(sqlite3_stmt* inner) noexcept
      : inner_(inner) {}

  [[nodiscard]] auto IsBusy() const noexcept -> bool;
  [[nodiscard]] auto IsReadOnly() const noexcept -> bool;
  [[nodiscard]] auto Sql() const noexcept -> std::string_view;

 private:
  sqlite3_stmt* inner_;
};

struct Statements : std::ranges::view_interface<Statements> {
  struct Iterator {
    using iterator_concept = std::forward_iterator_tag;
    using value_type = Statement;
    using difference_type = std::ptrdiff_t;

    constexpr Iterator() noexcept = default;

    [[nodiscard]] constexpr Iterator(sqlite3* db,
                                     sqlite3_stmt* current) noexcept
        : db_(db), current_(current) {}

    [[nodiscard]] constexpr auto operator*() const noexcept -> Statement {
      return Statement{current_};
    }

    auto operator++() noexcept -> Iterator&;

    constexpr auto operator++(int) noexcept -> Iterator {
      const Iterator previous = *this;
      ++*this;
      return previous;
    }

    [[nodiscard]] constexpr auto operator==(
        const Iterator& other) const noexcept -> bool = default;

    [[nodiscard]] constexpr auto operator==(std::default_sentinel_t /*end*/
    ) const noexcept -> bool {
      return current_ == nullptr;
    }

   private:
    sqlite3* db_ = nullptr;
    sqlite3_stmt* current_ = nullptr;
  };

  [[nodiscard]] constexpr explicit Statements(sqlite3* db) noexcept : db_(db) {}

  [[nodiscard]] auto begin() const noexcept -> Iterator;

  [[nodiscard]] constexpr auto end() const noexcept -> std::default_sentinel_t {
    return std::default_sentinel;
  }

 private:
  sqlite3* db_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_STATEMENT_HPP
