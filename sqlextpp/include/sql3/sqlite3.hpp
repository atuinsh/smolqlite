#ifndef SQLEXTPP_SQLITE3_HPP
#define SQLEXTPP_SQLITE3_HPP

#include "context.hpp"

extern "C" {
  struct sqlite3;
}

namespace sqlextpp {

struct Sqlite3 {
  [[nodiscard]] constexpr explicit Sqlite3(sqlite3* ptr) noexcept
      : inner_(ptr) {}

private:
  struct sqlite3* inner_;
};

} // namespace sqlextpp

#endif // SQLEXTPP_SQLITE3_HPP
