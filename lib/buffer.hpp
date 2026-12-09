#ifndef SMOLQLITE_BUFFER_HPP
#define SMOLQLITE_BUFFER_HPP

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace smolqlite {

template <typename T>
struct DefaultInitAllocator : std::allocator<T> {
  template <typename U>
  void construct(U* place) noexcept(
      std::is_nothrow_default_constructible_v<U>) {
    ::new (static_cast<void*>(place)) U;
  }

  template <typename U, typename... Args>
  void construct(U* place, Args&&... args) {
    std::construct_at(place, std::forward<Args>(args)...);
  }
};

using ByteBuffer = std::vector<std::byte, DefaultInitAllocator<std::byte>>;

}  // namespace smolqlite

#endif  // SMOLQLITE_BUFFER_HPP
