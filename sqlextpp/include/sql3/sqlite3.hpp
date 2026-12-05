#ifndef SQLEXTPP_SQLITE3_HPP
#define SQLEXTPP_SQLITE3_HPP

#include "context.hpp"
#include "client_data.hpp"

namespace sqlextpp {

struct Sqlite3 {
  [[nodiscard]] constexpr explicit Sqlite3(sqlite3* ptr) noexcept
      : inner_(ptr) {}

  [[nodiscard]] constexpr auto ClientData() noexcept -> struct ClientData {
    return sqlextpp::ClientData{inner_};
  }

private:
  struct sqlite3* inner_;
};

} // namespace sqlextpp

#endif // SQLEXTPP_SQLITE3_HPP
