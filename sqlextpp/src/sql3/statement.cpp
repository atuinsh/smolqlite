#include "sqlextpp/sql3/statement.hpp"

#include <sqlite3ext.h>

#include <string_view>

namespace sqlextpp {

auto Statement::IsBusy() const noexcept -> bool {
  return sqlite3_stmt_busy(inner_) != 0;
}

auto Statement::IsReadOnly() const noexcept -> bool {
  return sqlite3_stmt_readonly(inner_) != 0;
}

auto Statement::Sql() const noexcept -> std::string_view {
  const char* const sql = sqlite3_sql(inner_);
  return sql == nullptr ? std::string_view{} : std::string_view{sql};
}

auto Statements::Iterator::operator++() noexcept -> Iterator& {
  current_ = sqlite3_next_stmt(db_, current_);
  return *this;
}

auto Statements::begin() const noexcept -> Iterator {
  return Iterator{db_, sqlite3_next_stmt(db_, nullptr)};
}

}  // namespace sqlextpp
