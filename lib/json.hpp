#ifndef SMOLQLITE_JSON_HPP
#define SMOLQLITE_JSON_HPP

#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "sqlextpp/sql3/identifier.hpp"

// NOLINTBEGIN(readability-identifier-naming)
struct yyjson_doc;
struct yyjson_val;
struct yyjson_mut_doc;
struct yyjson_mut_val;
// NOLINTEND(readability-identifier-naming)

namespace smolqlite::json {

struct Error final : public std::runtime_error {
  template <typename... Args>
  Error(std::string_view path, std::format_string<Args...> message,
        Args&&... args)
      : std::runtime_error(
            Message(path, std::format(message, std::forward<Args>(args)...))) {}

 private:
  [[nodiscard]] static auto Message(std::string_view path,
                                    std::string_view message) -> std::string;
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

  template <typename T>
  [[nodiscard]] auto BoundedField(std::string_view key, T min, T max) const
      -> T {
    const auto value = Field<T>(key);
    if (value < min || value > max) {
      throw Error{
          Path(key), "expected between {} and {}, got {}", min, max, value,
      };
    }

    return value;
  }

  void RequireKeys(std::span<const std::string_view> known) const;

  [[nodiscard]] auto Path() const noexcept -> const std::string&;
  [[nodiscard]] auto Path(std::string_view key) const -> std::string;

 private:
  [[nodiscard]] auto Find(std::string_view key) const -> std::optional<Value>;
  [[nodiscard]] auto Require(std::string_view key) const -> Value;

  const yyjson_val* obj_;
  std::string path_;
};

struct Array {
  struct Iterator {
    using iterator_concept = std::forward_iterator_tag;
    using value_type = Value;
    using difference_type = std::ptrdiff_t;

    Iterator() = default;
    explicit Iterator(const Array& array) noexcept;

    [[nodiscard]] auto operator*() const -> Value;
    auto operator++() noexcept -> Iterator&;

    auto operator++(int) noexcept -> Iterator {
      auto previous = *this;
      ++*this;
      return previous;
    }

    [[nodiscard]] auto operator==(const Iterator& other) const noexcept
        -> bool = default;

    [[nodiscard]] auto operator==(
        std::default_sentinel_t /*end*/) const noexcept -> bool {
      return index_ == size_;
    }

   private:
    const Array* parent_ = nullptr;
    yyjson_val* element_ = nullptr;
    std::size_t index_ = 0;
    std::size_t size_ = 0;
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

template <>
auto Value::As<sqlextpp::Identifier>() const -> sqlextpp::Identifier;

struct Document {
  static auto Parse(std::string_view json) -> Document;

  template <typename T>
  [[nodiscard]] auto Root() const -> T {
    return RootValue().As<T>();
  }

 private:
  // IWYU pragma: no_forward_declare smolqlite::json::Document::Free
  struct Free {
    void operator()(yyjson_doc* doc) const noexcept;
  };

  explicit Document(yyjson_doc* doc) noexcept;

  [[nodiscard]] auto RootValue() const -> Value;

  std::unique_ptr<yyjson_doc, Free> doc_;
};

struct Writer {
  struct Value {
   private:
    friend struct Writer;

    explicit Value(yyjson_mut_val* value);

    yyjson_mut_val* value_;
  };

  using Member = std::pair<std::string_view, Value>;

  Writer();

  [[nodiscard]] auto String(std::string_view string) -> Value;
  [[nodiscard]] auto Number(std::uint64_t number) -> Value;
  [[nodiscard]] auto Object(std::initializer_list<Member> members) -> Value;

  template <std::ranges::input_range Values>
    requires std::convertible_to<std::ranges::range_reference_t<Values>, Value>
  [[nodiscard]] auto Array(Values&& values) -> Value {
    const Value array = EmptyArray();
    for (const Value value : values) {
      Append(array, value);
    }

    return array;
  }

  [[nodiscard]] auto Write(Value root) const -> std::string;

 private:
  // IWYU pragma: no_forward_declare smolqlite::json::Writer::Free
  struct Free {
    void operator()(yyjson_mut_doc* doc) const noexcept;
    void operator()(char* json) const noexcept;
  };

  [[nodiscard]] auto EmptyArray() -> Value;
  static void Append(Value array, Value value);

  std::unique_ptr<yyjson_mut_doc, Free> doc_;
};

}  // namespace smolqlite::json

#endif  // SMOLQLITE_JSON_HPP
