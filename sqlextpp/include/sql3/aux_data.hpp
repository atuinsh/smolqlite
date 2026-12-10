#ifndef SQLEXTPP_SQL3_AUX_DATA_HPP
#define SQLEXTPP_SQL3_AUX_DATA_HPP

#include <sqlite3ext.h>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>
#include "sqlextpp/sql3/memory.hpp"

namespace sqlextpp {

struct AuxData {
  [[nodiscard]] constexpr explicit AuxData(sqlite3_context* ctx) noexcept
      : ctx_(ctx) {}

  template <sql3::Ownable T, std::size_t Argument, typename... Args>
  // NOLINTNEXTLINE(readability-redundant-parentheses)
    requires(std::in_range<int>(Argument))
  constexpr auto TryEmplace(Args&&... args) -> std::pair<T&, bool> {
    constexpr auto kIndex = static_cast<int>(Argument);
    void* const existing = sqlite3_get_auxdata(ctx_, kIndex);
    if (existing != nullptr) {
      return {*static_cast<T*>(existing), false};
    }

    auto* const ptr = new (sql3::kHeap) T(std::forward<Args>(args)...);
    sqlite3_set_auxdata(ctx_, kIndex, ptr, &Destroy<T>);
    if (sqlite3_get_auxdata(ctx_, kIndex) != ptr) {
      throw std::bad_alloc{};
    }

    return {*ptr, true};
  }

 private:
  template <typename T>
  static constexpr void Destroy(void* ptr) noexcept {
    T* const value = static_cast<T*>(ptr);
    std::destroy_at(value);
    ::operator delete(value, sql3::kHeap);
  }

  sqlite3_context* ctx_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_SQL3_AUX_DATA_HPP
