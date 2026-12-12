#ifndef SQLEXTPP_EXTENSION_HPP
#define SQLEXTPP_EXTENSION_HPP

#include <concepts>

namespace sqlextpp {
struct Sqlite3;

template <typename E>
concept Extension = std::constructible_from<E, Sqlite3>;

}  // namespace sqlextpp

#endif  // SQLEXTPP_EXTENSION_HPP
