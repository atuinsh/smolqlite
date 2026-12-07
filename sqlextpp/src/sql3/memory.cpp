#include "sqlextpp/sql3/memory.hpp"

#include <sqlite3ext.h>

#include <cstddef>
#include <new>

namespace sqlextpp::sql3::detail {

void Freer::operator()(char* ptr) const noexcept {
  sqlite3_free(ptr);
}

}  // namespace sqlextpp::sql3::detail

auto operator new(std::size_t size, sqlextpp::sql3::Heap /*heap*/) -> void* {
  void* const ptr = sqlite3_malloc64(size);
  if (ptr == nullptr) {
    throw std::bad_alloc{};
  }

  return ptr;
}

void operator delete(void* ptr, sqlextpp::sql3::Heap /*heap*/) noexcept {
  sqlite3_free(ptr);
}
