#ifndef SQLEXTPP_SQL3_VALUE_HPP
#define SQLEXTPP_SQL3_VALUE_HPP

#include <sqlite3ext.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/storage_class.hpp"
#include "sqlextpp/sql3/string.hpp"
#include "sqlextpp/sql3/types.hpp"

SQLITE_EXTENSION_INIT3

namespace sqlextpp {

struct Value {
  [[nodiscard]] constexpr explicit Value(sqlite3_value* inner) noexcept
      : inner_(inner) {}

  template <typename T>
  [[nodiscard]] auto As() const -> T {
    if constexpr (detail::kIsOptional<T>) {
      if (Class() == StorageClass::kNull) {
        return std::nullopt;
      }
      return As<typename T::value_type>();
    } else if constexpr (std::same_as<T, AnyValue>) {
      switch (Class()) {
        case StorageClass::kInteger:
          return AnyValue{As<std::int64_t>()};
        case StorageClass::kReal:
          return AnyValue{As<double>()};
        case StorageClass::kText:
          return AnyValue{As<std::string_view>()};
        case StorageClass::kBlob:
          return AnyValue{As<std::span<const std::byte>>()};
        case StorageClass::kNull:
          throw exception::TypeMismatch{"a non-NULL value",
                                        StorageClass::kNull};
      }

      throw exception::Internal{};
    } else if constexpr (detail::Integer<T>) {
      Expect(StorageClass::kInteger);
      const std::int64_t value = sqlite3_value_int64(inner_);
      if (!std::in_range<T>(value)) {
        throw exception::OutOfRange{
            value,
            std::numeric_limits<T>::min(),
            std::numeric_limits<T>::max(),
        };
      }
      return static_cast<T>(value);
    } else if constexpr (std::same_as<T, double>) {
      Expect(StorageClass::kReal);
      return sqlite3_value_double(inner_);
    } else if constexpr (std::same_as<T, std::string_view>) {
      Expect(StorageClass::kText);
      const unsigned char* const text = sqlite3_value_text(inner_);
      if (text == nullptr) {
        throw std::bad_alloc{};
      }
      return {reinterpret_cast<const char*>(text), Bytes()};
    } else if constexpr (std::same_as<T, std::span<const std::byte>>) {
      Expect(StorageClass::kBlob);
      const void* const blob = sqlite3_value_blob(inner_);
      const std::size_t size = Bytes();
      if (blob == nullptr && size != 0) {
        throw std::bad_alloc{};
      }
      return {static_cast<const std::byte*>(blob), size};
    } else if constexpr (std::same_as<T, EncodedTextView>) {
      Expect(StorageClass::kText);
      const void* const text = sqlite3_value_blob(inner_);
      const std::size_t size = Bytes();
      if (text == nullptr && size != 0) {
        throw std::bad_alloc{};
      }
      return {
          .Bytes = {static_cast<const std::byte*>(text), size},
          .Encoding = Encoding(),
      };
    } else {
      static_assert(false, "no conversion from a sqlite3 value to this type");
    }
  }

  [[nodiscard]] auto Class() const noexcept -> StorageClass;

  [[nodiscard]] auto Encoding() const noexcept -> TextEncoding;

 private:
  friend struct Context;

  void Expect(StorageClass expected) const;

  [[nodiscard]] auto Bytes() const noexcept -> std::size_t;

  sqlite3_value* inner_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_VALUE_HPP
