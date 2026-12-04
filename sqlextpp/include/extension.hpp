#ifndef SQLEXTPP_EXTENSION_HPP
#define SQLEXTPP_EXTENSION_HPP

#include <concepts>
#include "sqlite3.hpp"

namespace sqlextpp {

template <typename E>
concept Extension = std::constructible_from<Sqlite3>;

} // namespace sqlextpp

#endif // SQLEXTPP_EXTENSION_HPP
