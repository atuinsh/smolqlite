#ifndef SQLEXTPP_SQL3_MEMORY_HPP
#define SQLEXTPP_SQL3_MEMORY_HPP

#include <sqlite3ext.h>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>
#include "sqlextpp/math.hpp"

SQLITE_EXTENSION_INIT3

namespace sqlextpp::sql3 {

inline constexpr std::size_t kMallocAlignment = 8;

struct Heap {};

inline constexpr Heap kHeap{};

namespace detail {

struct Freer {
  constexpr void operator()(char* ptr) const noexcept { sqlite3_free(ptr); }
};

}  // namespace detail

/// Unique pointer managed inside sqlite's memory space.
template <typename T>
using UniquePtr = std::unique_ptr<T, detail::Freer>;

/// Allocator which allocates and frees inside of sqlite's memory space.
template <typename T>
class Allocator {
 public:
  using value_type = T;

  constexpr Allocator() noexcept = default;

  template <typename U>
  constexpr explicit(false) Allocator(const Allocator<U>& /*other*/
                                      ) noexcept {}

  [[nodiscard]] constexpr auto allocate(std::size_t num) -> T* {
    static_assert(alignof(T) <= kMallocAlignment,
                  "sqlite3_malloc64 only guarantees 8-byte alignment");

    if (num == 0) [[unlikely]] {
      return nullptr;
    }

    const auto num_bytes = MulOverflow(sizeof(T), num);
    if (!num_bytes) [[unlikely]] {
      throw std::bad_array_new_length{};
    }

    void* const ptr = sqlite3_malloc64(*num_bytes);
    if (ptr == nullptr) {
      throw std::bad_alloc{};
    }

    return static_cast<T*>(ptr);
  }

  constexpr void deallocate(T* ptr, std::size_t /*num*/) noexcept {
    sqlite3_free(ptr);
  }

  template <typename U>
  [[nodiscard]] constexpr auto operator==(const Allocator<U>& /*other*/
  ) const noexcept -> bool {
    return true;
  }
};

}  // namespace sqlextpp::sql3

[[nodiscard]] inline auto operator new(std::size_t size,
                                       sqlextpp::sql3::Heap /*heap*/) -> void* {
  void* const ptr = sqlite3_malloc64(size);
  if (ptr == nullptr) {
    throw std::bad_alloc{};
  }

  return ptr;
}

inline void operator delete(void* ptr, sqlextpp::sql3::Heap /*heap*/) noexcept {
  sqlite3_free(ptr);
}

#endif  // SQLEXTPP_SQL3_MEMORY_HPP
