#ifndef SQLEXTPP_SQL3_QUERY_HPP
#define SQLEXTPP_SQL3_QUERY_HPP

#include <sqlite3ext.h>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/storage_class.hpp"

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

class Cursor;

template <typename T>
concept Borrowable = std::is_lvalue_reference_v<T> ||
                     std::is_arithmetic_v<std::remove_cvref_t<T>> ||
                     std::is_pointer_v<std::remove_cvref_t<T>> ||
                     std::ranges::borrowed_range<T> ||
                     std::same_as<std::remove_cvref_t<T>, AnyValue>;

struct Query {
  Query(const Query&) = delete;
  Query(Query&&) = delete;
  auto operator=(const Query&) -> Query& = delete;
  auto operator=(Query&&) -> Query& = delete;
  ~Query();

  /// Binds `values` to `?1`, `?2`, ... without copying them, so they must
  /// outlive the cursor.
  template <Borrowable... Ts>
  [[nodiscard]] auto Open(Ts&&... values) [[clang::lifetimebound]] -> Cursor;

 private:
  friend class Cursor;
  friend struct Sqlite3;

  Query(sqlite3* db, std::string_view sql);

  void Claim(std::size_t values);

  template <typename T>
  void BindValue(int index, const T& value) {
    if constexpr (std::same_as<T, AnyValue>) {
      std::visit(
          [this, index](const auto& alternative) -> void {
            this->BindValue(index, alternative);
          },
          value);
    } else if constexpr (std::same_as<T, std::int64_t>) {
      BindInt(index, value);
    } else if constexpr (std::same_as<T, double>) {
      BindDouble(index, value);
    } else if constexpr (std::convertible_to<const T&, std::string_view>) {
      BindText(index, value);
    } else if constexpr (std::convertible_to<const T&,
                                             std::span<const std::byte>>) {
      BindBlob(index, value);
    } else {
      static_assert(false, "no binding from this type to a sqlite3 value");
    }
  }

  void BindInt(int index, std::int64_t value);
  void BindDouble(int index, double value);
  void BindText(int index, std::string_view text);
  void BindBlob(int index, std::span<const std::byte> blob);

  sqlite3* db_;
  sqlite3_stmt* inner_ = nullptr;
  bool open_ = false;
};

class Cursor : public std::ranges::view_interface<Cursor> {
 public:
  struct Iterator {
    using iterator_concept = std::input_iterator_tag;
    using value_type = Cursor;
    using difference_type = std::ptrdiff_t;

    constexpr Iterator() noexcept = default;

    [[nodiscard]] constexpr explicit Iterator(Cursor* cursor) noexcept
        : cursor_(cursor) {}

    [[nodiscard]] constexpr auto operator*() const noexcept -> const Cursor& {
      return *cursor_;
    }

    auto operator++() -> Iterator&;

    constexpr void operator++(int) { ++*this; }

    [[nodiscard]] constexpr auto operator==(std::default_sentinel_t /*end*/
    ) const noexcept -> bool {
      return cursor_ == nullptr;
    }

   private:
    Cursor* cursor_ = nullptr;
  };

  Cursor(const Cursor&) = delete;
  Cursor(Cursor&& other) noexcept;
  auto operator=(const Cursor&) -> Cursor& = delete;
  auto operator=(Cursor&& other) noexcept -> Cursor&;
  ~Cursor();

  [[nodiscard]] auto Step() -> bool;

  void Exec();

  [[nodiscard]] auto begin() -> Iterator;

  [[nodiscard]] constexpr auto end() const noexcept -> std::default_sentinel_t {
    return std::default_sentinel;
  }

  [[nodiscard]] auto Text(int column) const -> std::optional<std::string_view>;

  [[nodiscard]] auto Int(int column) const noexcept -> std::int64_t;

  [[nodiscard]] auto Blob(int column) const
      -> std::optional<std::span<const std::byte>>;

  [[nodiscard]] auto Any(int column) const -> std::optional<AnyValue>;

 private:
  friend struct Query;

  [[nodiscard]] constexpr explicit Cursor(Query* query) noexcept
      : query_(query) {}

  [[nodiscard]] auto Class(int column) const noexcept -> StorageClass;

  void Close() noexcept;

  Query* query_;
};

template <Borrowable... Ts>
auto Query::Open(Ts&&... values) -> Cursor {
  Claim(sizeof...(Ts));
  Cursor cursor{this};
  [&]<std::size_t... Is>(std::index_sequence<Is...> /*indices*/) -> void {
    (BindValue(static_cast<int>(Is + 1), std::forward<Ts>(values)), ...);
  }(std::index_sequence_for<Ts...>{});
  return cursor;
}

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_QUERY_HPP
