#include "sqlite3_merge.hpp"
#include <string_view>
#include "version.hpp"

SQLITE_EXTENSION_INIT1

namespace sp {

auto VersionFxn::operator()() const noexcept -> std::string_view {
  return sp::kVersionStr;
}

}  // namespace sp

SQLEXTPP(sqlitemerge, sp::Sql3Pack);
