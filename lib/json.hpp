#ifndef SQLITE3_MERGE_JSON_HPP
#define SQLITE3_MERGE_JSON_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
struct yyjson_doc;
struct yyjson_val;
// NOLINTEND(readability-identifier-naming)

namespace sqlmerg::json {

struct Error final : public std::runtime_error {
  Error(std::string_view path, std::string_view message);
};

namespace detail {

template <typename T>
concept Optional = std::same_as<T, std::optional<typename T::value_type>>;

}  // namespace detail

struct Value {
  Value(const yyjson_val* value, std::string path);

  template <typename T>
  [[nodiscard]] auto As() const -> T {
    static_assert(false, "no JSON conversion to this type");
  }

 private:
  const yyjson_val* value_;
  std::string path_;
};

struct Member {
  std::string_view Key;
  Value Val;
};

struct Object {
  struct Iterator {
    using iterator_concept = std::input_iterator_tag;
    using value_type = Member;
    using difference_type = std::ptrdiff_t;

    explicit Iterator(const Object& object) noexcept;

    [[nodiscard]] auto operator*() const -> Member;
    auto operator++() noexcept -> Iterator&;
    void operator++(int) noexcept { ++*this; }

    [[nodiscard]] auto operator==(
        std::default_sentinel_t /*end*/) const noexcept -> bool {
      return index_ == size_;
    }

   private:
    const Object* parent_;
    yyjson_val* key_;
    std::size_t index_ = 0;
    std::size_t size_;
  };

  Object(const yyjson_val* value, std::string path);

  [[nodiscard]] auto begin() const noexcept -> Iterator {
    return Iterator{*this};
  }

  [[nodiscard]] auto end() const noexcept -> std::default_sentinel_t {
    return std::default_sentinel;
  }

  template <typename T>
  [[nodiscard]] auto Field(std::string_view key) const -> T {
    if constexpr (detail::Optional<T>) {
      return Find(key).transform([](const Value& value) ->
                                 typename T::value_type {
                                   return value.As<typename T::value_type>();
                                 });
    } else {
      return Require(key).As<T>();
    }
  }

  void RejectUnknownKeys(std::span<const std::string_view> known) const;

  [[nodiscard]] auto Path(std::string_view key) const -> std::string;

 private:
  [[nodiscard]] auto Find(std::string_view key) const -> std::optional<Value>;
  [[nodiscard]] auto Require(std::string_view key) const -> Value;

  const yyjson_val* obj_;
  std::string path_;
};

struct Array {
  struct Iterator {
    using iterator_concept = std::input_iterator_tag;
    using value_type = Value;
    using difference_type = std::ptrdiff_t;

    explicit Iterator(const Array& array) noexcept;

    [[nodiscard]] auto operator*() const -> Value;
    auto operator++() noexcept -> Iterator&;
    void operator++(int) noexcept { ++*this; }

    [[nodiscard]] auto operator==(
        std::default_sentinel_t /*end*/) const noexcept -> bool {
      return index_ == size_;
    }

   private:
    const Array* parent_;
    yyjson_val* element_;
    std::size_t index_ = 0;
    std::size_t size_;
  };

  Array(const yyjson_val* value, std::string path);

  [[nodiscard]] auto begin() const noexcept -> Iterator {
    return Iterator{*this};
  }

  [[nodiscard]] auto end() const noexcept -> std::default_sentinel_t {
    return std::default_sentinel;
  }

  [[nodiscard]] auto Size() const noexcept -> std::size_t;
  [[nodiscard]] auto Path() const noexcept -> const std::string&;

  template <typename T>
  [[nodiscard]] auto Elements() const -> std::vector<T> {
    return *this | std::views::transform([](const Value& value) -> T {
      return value.As<T>();
    }) | std::ranges::to<std::vector>();
  }

 private:
  const yyjson_val* array_;
  std::string path_;
};

template <>
auto Value::As<std::string_view>() const -> std::string_view;

template <>
auto Value::As<std::string>() const -> std::string;

template <>
auto Value::As<std::uint64_t>() const -> std::uint64_t;

template <>
auto Value::As<Object>() const -> Object;

template <>
auto Value::As<Array>() const -> Array;

struct Document {
  static auto Parse(std::string_view json) -> Document;

  template <typename T>
  [[nodiscard]] auto Root() const -> T {
    return RootValue().As<T>();
  }

 private:
  struct Free {
    void operator()(yyjson_doc* doc) const noexcept;
  };

  explicit Document(yyjson_doc* doc) noexcept;

  [[nodiscard]] auto RootValue() const -> Value;

  std::unique_ptr<yyjson_doc, Free> doc_;
};

}  // namespace sqlmerg::json

#endif  // SQLITE3_MERGE_JSON_HPP
