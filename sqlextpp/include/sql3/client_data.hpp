#ifndef SQLEXTPP_SQL3_CLIENT_DATA_HPP
#define SQLEXTPP_SQL3_CLIENT_DATA_HPP

#include <sqlite3ext.h>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/memory.hpp"

namespace sqlextpp {

struct ClientData {
  [[nodiscard]] constexpr explicit ClientData(struct sqlite3* db) noexcept
      : db_(db) {}

  [[nodiscard]] constexpr auto Contains(const char* key) const noexcept
      -> bool {
    return sqlite3_get_clientdata(db_, key) != nullptr;
  }

  /// @throws std::out_of_range if value not found.
  ///
  /// Undefined behavior to cast with wrong object.
  template <typename T>
  constexpr auto At(const char* key) const -> T& {
    void* const data = sqlite3_get_clientdata(db_, key);

    if (data == nullptr) {
      throw std::out_of_range{key};
    }

    return *static_cast<T*>(data);
  }

  template <typename T, typename... Args>
  constexpr auto TryEmplace(const char* key, Args&&... args)
      -> std::pair<T&, bool> {
    static_assert(std::is_nothrow_destructible_v<T>,
                  "sqlite3 runs client data destructors from C");
    static_assert(alignof(T) <= sql3::kMallocAlignment,
                  "sqlite3_malloc64 only guarantees 8-byte alignment");

    void* const existing = sqlite3_get_clientdata(db_, key);
    if (existing != nullptr) {
      return {*static_cast<T*>(existing), false};
    }

    auto* const ptr = new (sql3::kHeap) T(std::forward<Args>(args)...);

    switch (sqlite3_set_clientdata(db_, key, ptr, &Destroy<T>)) {
      case SQLITE_OK:
        return {*ptr, true};
      case SQLITE_NOMEM:
        throw std::bad_alloc{};
      default:
        throw exception::Internal{};
    }
  }

  constexpr void Erase(const char* key) noexcept {
    sqlite3_set_clientdata(db_, key, nullptr, nullptr);
  }

 private:
  template <typename T>
  static constexpr void Destroy(void* ptr) noexcept {
    T* const value = static_cast<T*>(ptr);
    std::destroy_at(value);
    ::operator delete(value, sql3::kHeap);
  }

  struct sqlite3* db_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_CLIENT_DATA_HPP
