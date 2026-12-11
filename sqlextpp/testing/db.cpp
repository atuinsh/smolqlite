#include "sqlextpp/testing/db.hpp"

// The plain API, not sqlite3ext.h: these calls must reach the linked sqlite
// directly, since `sqlite3_api` is unset until the first database opens.
#include <sqlite3.h>

#include <format>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "sqlextpp/testing/api.hpp"

namespace sqlextpp::testing {

namespace {

struct Free {
  void operator()(char* ptr) const noexcept { sqlite3_free(ptr); }
};

struct Finalize {
  void operator()(sqlite3_stmt* stmt) const noexcept { sqlite3_finalize(stmt); }
};

void RegisterApi() {
  static const int kRegistered =
      sqlite3_auto_extension(reinterpret_cast<void (*)()>(&InitApi));
  if (kRegistered != SQLITE_OK) {
    throw std::runtime_error{sqlite3_errstr(kRegistered)};
  }
}

}  // namespace

Db::Db() : Db(":memory:") {}

Db::Db(const char* filename) {
  RegisterApi();
  const int err = sqlite3_open_v2(
      filename, &db_,
      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_URI, nullptr);
  if (err != SQLITE_OK) {
    const std::string message = sqlite3_errmsg(db_);
    sqlite3_close(db_);
    throw std::runtime_error{message};
  }
}

Db::~Db() {
  sqlite3_close(db_);
}

auto Db::Get() const noexcept -> sqlite3* {
  return db_;
}

void Db::Load(const char* path, const char* entry) const {
  if (sqlite3_db_config(db_, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 1,
                        nullptr) != SQLITE_OK) {
    throw std::runtime_error{sqlite3_errmsg(db_)};
  }

  char* raw = nullptr;
  const int err = sqlite3_load_extension(db_, path, entry, &raw);
  const std::unique_ptr<char, Free> error{raw};
  if (err != SQLITE_OK) {
    throw std::runtime_error{error ? error.get() : sqlite3_errstr(err)};
  }
}

void Db::Exec(const char* sql) const {
  if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
    throw std::runtime_error{sqlite3_errmsg(db_)};
  }
}

auto Db::Eval(std::string_view expr) const -> std::string {
  const std::string sql = std::format("SELECT quote({})", expr);
  sqlite3_stmt* raw = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &raw, nullptr) != SQLITE_OK) {
    throw std::runtime_error{sqlite3_errmsg(db_)};
  }

  const std::unique_ptr<sqlite3_stmt, Finalize> stmt{raw};
  if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
    throw std::runtime_error{sqlite3_errmsg(db_)};
  }

  return reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), 0));
}

}  // namespace sqlextpp::testing
