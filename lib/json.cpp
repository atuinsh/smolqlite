#include "json.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/identifier.hpp"

namespace smolqlite::json {

auto Error::Message(std::string_view path, std::string_view message)
    -> std::string {
  return path.empty() ? std::string{message}
                      : std::format("{}: {}", path, message);
}

Value::Value(const yyjson_val* value, std::string path)
    : value_(value), path_(std::move(path)) {}

template <>
auto Value::As<std::string_view>() const -> std::string_view {
  if (!yyjson_is_str(value_)) {
    throw Error{path_, "expected a string"};
  }

  return {yyjson_get_str(value_), yyjson_get_len(value_)};
}

template <>
auto Value::As<std::string>() const -> std::string {
  return std::string{As<std::string_view>()};
}

template <>
auto Value::As<sqlextpp::Identifier>() const -> sqlextpp::Identifier {
  try {
    return sqlextpp::Identifier{As<std::string>()};
  } catch (const sqlextpp::exception::InvalidIdentifier& err) {
    throw Error{path_, "{}", err.what()};
  }
}

template <>
auto Value::As<std::uint64_t>() const -> std::uint64_t {
  if (yyjson_is_uint(value_)) {
    return yyjson_get_uint(value_);
  }

  if (yyjson_is_sint(value_)) {
    const std::int64_t number = yyjson_get_sint(value_);
    if (number < 0) {
      throw Error{path_, "expected a non-negative integer, got {}", number};
    }

    return static_cast<std::uint64_t>(number);
  }

  if (yyjson_is_raw(value_)) {
    throw Error{
        path_, "expected a 64-bit integer, got {}",
        std::string_view{yyjson_get_raw(value_), yyjson_get_len(value_)}};
  }

  throw Error{path_, "expected an integer"};
}

template <>
auto Value::As<Object>() const -> Object {
  return Object{value_, path_};
}

template <>
auto Value::As<Array>() const -> Array {
  return Array{value_, path_};
}

Object::Iterator::Iterator(const Object& object) noexcept
    : parent_(&object),
      key_(unsafe_yyjson_get_first(object.obj_)),
      size_(yyjson_obj_size(object.obj_)) {}

auto Object::Iterator::operator*() const -> Member {
  const std::string_view key{yyjson_get_str(key_), yyjson_get_len(key_)};
  return {
      .Key = key,
      .Val = Value{yyjson_obj_iter_get_val(key_), parent_->Path(key)},
  };
}

auto Object::Iterator::operator++() noexcept -> Iterator& {
  key_ = unsafe_yyjson_get_next(yyjson_obj_iter_get_val(key_));
  ++index_;
  return *this;
}

Object::Object(const yyjson_val* value, std::string path)
    : obj_(value), path_(std::move(path)) {
  if (!yyjson_is_obj(obj_)) {
    throw Error{path_, "expected an object"};
  }
}

void Object::RequireKeys(std::span<const std::string_view> known) const {
  const auto is_known = [known](std::string_view key) -> bool {
    return std::ranges::contains(known, key);
  };

  const auto unknown = std::ranges::find_if_not(*this, is_known, &Member::Key);
  if (unknown == std::default_sentinel) {
    return;
  }

  throw Error{path_, "unknown key {:?}", (*unknown).Key};
}

auto Object::Path() const noexcept -> const std::string& {
  return path_;
}

auto Object::Path(std::string_view key) const -> std::string {
  return path_.empty() ? std::string{key} : std::format("{}.{}", path_, key);
}

auto Object::Find(std::string_view key) const -> std::optional<Value> {
  std::optional<Value> found;
  for (const Member& member : *this) {
    if (member.Key != key) {
      continue;
    }

    if (found) {
      throw Error{path_, "duplicate key {:?}", key};
    }

    found = member.Val;
  }

  return found;
}

auto Object::Require(std::string_view key) const -> Value {
  std::optional<Value> value = Find(key);
  if (!value) {
    throw Error{path_, "missing key {:?}", key};
  }

  return *std::move(value);
}

Array::Iterator::Iterator(const Array& array) noexcept
    : parent_(&array),
      element_(unsafe_yyjson_get_first(array.array_)),
      size_(yyjson_arr_size(array.array_)) {}

auto Array::Iterator::operator*() const -> Value {
  return Value{element_, std::format("{}[{}]", parent_->path_, index_)};
}

auto Array::Iterator::operator++() noexcept -> Iterator& {
  element_ = unsafe_yyjson_get_next(element_);
  ++index_;
  return *this;
}

Array::Array(const yyjson_val* value, std::string path)
    : array_(value), path_(std::move(path)) {
  if (!yyjson_is_arr(array_)) {
    throw Error{path_, "expected an array"};
  }
}

auto Array::Size() const noexcept -> std::size_t {
  return yyjson_arr_size(array_);
}

auto Array::Path() const noexcept -> const std::string& {
  return path_;
}

auto Document::Parse(std::string_view json) -> Document {
  if (json.empty()) {
    throw Error{std::string_view{}, "invalid JSON: input is empty"};
  }

  yyjson_read_err error{};
  yyjson_doc* const doc =
      yyjson_read_opts(const_cast<char*>(json.data()), json.size(),
                       YYJSON_READ_BIGNUM_AS_RAW, nullptr, &error);
  if (doc != nullptr) {
    return Document{doc};
  }

  if (error.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION) {
    throw std::bad_alloc{};
  }

  throw Error{std::string_view{}, "invalid JSON at byte {}: {}", error.pos,
              error.msg};
}

void Document::Free::operator()(yyjson_doc* doc) const noexcept {
  yyjson_doc_free(doc);
}

Document::Document(yyjson_doc* doc) noexcept : doc_(doc) {}

auto Document::RootValue() const -> Value {
  return Value{yyjson_doc_get_root(doc_.get()), {}};
}

Writer::Value::Value(yyjson_mut_val* value) : value_(value) {
  if (value_ == nullptr) {
    throw std::bad_alloc{};
  }
}

Writer::Writer() : doc_(yyjson_mut_doc_new(nullptr)) {
  if (!doc_) {
    throw std::bad_alloc{};
  }
}

auto Writer::String(std::string_view string) -> Value {
  return Value{yyjson_mut_strncpy(doc_.get(), string.data(), string.size())};
}

auto Writer::Number(std::uint64_t number) -> Value {
  return Value{yyjson_mut_uint(doc_.get(), number)};
}

auto Writer::Object(std::initializer_list<Member> members) -> Value {
  const Value object{yyjson_mut_obj(doc_.get())};
  for (const auto& [key, value] : members) {
    yyjson_mut_obj_add(object.value_, String(key).value_, value.value_);
  }

  return object;
}

auto Writer::Write(Value root) const -> std::string {
  std::size_t size = 0;
  yyjson_write_err error{};
  const std::unique_ptr<char, Free> json{
      yyjson_mut_val_write_opts(root.value_, YYJSON_WRITE_NOFLAG, nullptr,
                                &size, &error),
  };
  if (json) {
    return std::string{json.get(), size};
  }

  if (error.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION) {
    throw std::bad_alloc{};
  }

  throw Error{std::string_view{}, "cannot write JSON: {}", error.msg};
}

void Writer::Free::operator()(yyjson_mut_doc* doc) const noexcept {
  yyjson_mut_doc_free(doc);
}

void Writer::Free::operator()(char* json) const noexcept {
  std::free(json);
}

auto Writer::EmptyArray() -> Value {
  return Value{yyjson_mut_arr(doc_.get())};
}

void Writer::Append(Value array, Value value) {
  yyjson_mut_arr_append(array.value_, value.value_);
}

}  // namespace smolqlite::json
