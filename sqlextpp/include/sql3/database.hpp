#ifndef SQLEXTPP_SQL3_DATABASE_HPP
#define SQLEXTPP_SQL3_DATABASE_HPP

#include <sqlite3ext.h>

#include <cstddef>
#include <ranges>
#include <string_view>

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

struct Database {
  std::string_view Name;
  std::string_view File;
  unsigned int DataVersion;
};

struct Databases : std::ranges::view_interface<Databases> {
  struct Iterator {
    using iterator_concept = std::forward_iterator_tag;
    using value_type = Database;
    using difference_type = std::ptrdiff_t;

    constexpr Iterator() noexcept = default;

    [[nodiscard]] constexpr Iterator(sqlite3* db, int index) noexcept
        : db_(db), index_(index) {}

    [[nodiscard]] auto operator*() const noexcept -> Database;

    constexpr auto operator++() noexcept -> Iterator& {
      ++index_;
      return *this;
    }

    constexpr auto operator++(int) noexcept -> Iterator {
      const Iterator previous = *this;
      ++*this;
      return previous;
    }

    [[nodiscard]] constexpr auto operator==(
        const Iterator& other) const noexcept -> bool = default;

    [[nodiscard]] auto operator==(std::default_sentinel_t /*end*/
    ) const noexcept -> bool;

   private:
    sqlite3* db_ = nullptr;
    int index_ = 0;
  };

  [[nodiscard]] constexpr explicit Databases(sqlite3* db) noexcept : db_(db) {}

  [[nodiscard]] constexpr auto begin() const noexcept -> Iterator {
    return Iterator{db_, 0};
  }

  [[nodiscard]] constexpr auto end() const noexcept -> std::default_sentinel_t {
    return std::default_sentinel;
  }

 private:
  sqlite3* db_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_DATABASE_HPP
