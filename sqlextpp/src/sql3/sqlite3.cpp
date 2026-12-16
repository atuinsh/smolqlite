#include "sqlextpp/sql3/sqlite3.hpp"

#include <sqlite3ext.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/identifier.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/statement.hpp"
#include "sqlextpp/sql3/string.hpp"

namespace sqlextpp {

namespace {

constexpr std::string_view kEncodingSql = "PRAGMA encoding";

constexpr auto kEncodings =
    std::to_array<std::pair<std::string_view, TextEncoding>>({
        {"UTF-8", TextEncoding::kUtf8},
        {"UTF-16le", TextEncoding::kUtf16le},
        {"UTF-16be", TextEncoding::kUtf16be},
    });

}  // namespace

auto Sqlite3::ActiveWriter() const noexcept -> std::optional<Statement> {
  const auto statements = Statements();
  const auto writer =
      std::ranges::find_if(statements, [](const Statement& statement) -> bool {
        return statement.IsBusy() && !statement.IsReadOnly();
      });
  return writer == statements.end() ? std::nullopt : std::optional{*writer};
}

auto Sqlite3::IsAutocommit() const noexcept -> bool {
  return sqlite3_get_autocommit(inner_) != 0;
}

auto Sqlite3::HasAttachedDbs() const noexcept -> bool {
  constexpr int kFirstAttachedDb = 2;
  return sqlite3_db_name(inner_, kFirstAttachedDb) != nullptr;
}

auto Sqlite3::TotalChanges() const noexcept -> std::int64_t {
  return sqlite3_total_changes64(inner_);
}

auto Sqlite3::DataVersion() const -> unsigned int {
  unsigned int version = 0;
  ConsumeSqliteError(
      inner_, sqlite3_file_control(inner_, "main", SQLITE_FCNTL_DATA_VERSION,
                                   &version));
  return version;
}

auto Sqlite3::Encoding() const -> TextEncoding {
  auto pragma = Prepare(kEncodingSql);
  auto found = pragma.Open();
  const std::string_view name =
      found.Step() ? found.Text(0).value_or("") : std::string_view{};
  // libc++ returns T* for std::array::iterator and msvc uses a custom type
  // NOLINTNEXTLINE(readability-qualified-auto)
  const auto encoding = std::ranges::find(
      kEncodings, name, &decltype(kEncodings)::value_type::first);
  if (encoding == kEncodings.end()) {
    throw exception::UnknownPragmaValue{"encoding", name};
  }

  return encoding->second;
}

void Sqlite3::Exec(const char* sql) {
  ConsumeSqliteError(inner_,
                     sqlite3_exec(inner_, sql, nullptr, nullptr, nullptr));
}

auto Sqlite3::TryExec(const char* sql) noexcept -> bool {
  return sqlite3_exec(inner_, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

auto Sqlite3::Prepare(std::string_view sql) const -> Query {
  return Query{inner_, sql};
}

auto Sqlite3::HasColumn(std::string_view table, const Identifier& column) const
    -> bool {
  const std::string table_name{table};
  const std::string column_name{std::string_view{column}};
  const int err = sqlite3_table_column_metadata(
      inner_, "main", table_name.c_str(), column_name.c_str(), nullptr, nullptr,
      nullptr, nullptr, nullptr);
  if (err == SQLITE_ERROR) {
    return false;
  }

  ConsumeSqliteError(inner_, err);
  return true;
}

}  // namespace sqlextpp
