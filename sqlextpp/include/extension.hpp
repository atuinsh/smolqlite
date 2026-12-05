#ifndef SQLEXTPP_EXTENSION_HPP
#define SQLEXTPP_EXTENSION_HPP

#include <concepts>
#include "sqlextpp/sql3/sqlite3.hpp"

namespace sqlextpp {

template <typename E>
concept Extension = std::constructible_from<E, Sqlite3>;

}  // namespace sqlextpp

#endif  // SQLEXTPP_EXTENSION_HPP
