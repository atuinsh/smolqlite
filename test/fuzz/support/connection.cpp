#include "fuzz/connection.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "smolqlite/algos.hpp"

extern "C" auto sqlite3_smolqlite_init(sqlite3* db, char** pzErrMsg,
                                       const sqlite3_api_routines* pApi) -> int;
#include "fuzz/phrases.hpp"

namespace smolqlite::fuzz {

namespace {

constexpr unsigned kPrimaryCodeMask = 0xff;
constexpr std::size_t kLiteralBytes = 48;

[[nodiscard]] auto Truncated(std::string_view bytes) -> std::string_view {
  return bytes.substr(0, std::min(bytes.size(), kLiteralBytes));
}

[[nodiscard]] auto Hex(std::string_view bytes) -> std::string {
  std::string hex;
  for (const char byte : Truncated(bytes)) {
    std::format_to(std::back_inserter(hex), "{:02x}",
                   static_cast<unsigned char>(byte));
  }

  return hex;
}

[[nodiscard]] auto ColumnBytes(const void* data, int size) -> std::string {
  if (data == nullptr) {
    return {};
  }

  return {static_cast<const char*>(data), static_cast<std::size_t>(size)};
}

[[nodiscard]] auto Column(sqlite3_stmt* stmt, int index, TextEncoding encoding)
    -> Value {
  switch (sqlite3_column_type(stmt, index)) {
    case SQLITE_INTEGER:
      return sqlite3_column_int64(stmt, index);
    case SQLITE_FLOAT:
      return Real{sqlite3_column_double(stmt, index)};
    case SQLITE_TEXT: {
      if (encoding == TextEncoding::kUtf16) {
        const void* text = sqlite3_column_text16(stmt, index);
        return Text{ColumnBytes(text, sqlite3_column_bytes16(stmt, index))};
      }

      const void* text = sqlite3_column_text(stmt, index);
      return Text{ColumnBytes(text, sqlite3_column_bytes(stmt, index))};
    }
    case SQLITE_BLOB: {
      const void* blob = sqlite3_column_blob(stmt, index);
      return Blob{ColumnBytes(blob, sqlite3_column_bytes(stmt, index))};
    }
    default:
      return std::monostate{};
  }
}

[[nodiscard]] auto Bind(sqlite3_stmt* stmt, int index, const Value& value)
    -> int {
  return std::visit(
      Overloaded{
          [&](std::monostate) -> int { return sqlite3_bind_null(stmt, index); },
          [&](std::int64_t integer) -> int {
            return sqlite3_bind_int64(stmt, index, integer);
          },
          [&](Real real) -> int {
            return sqlite3_bind_double(stmt, index, real.Value);
          },
          [&](const Text& text) -> int {
            return sqlite3_bind_text64(stmt, index, text.Bytes.data(),
                                       text.Bytes.size(), SQLITE_TRANSIENT,
                                       SQLITE_UTF8);
          },
          [&](const Blob& blob) -> int {
            return sqlite3_bind_blob64(stmt, index, blob.Bytes.data(),
                                       blob.Bytes.size(), SQLITE_TRANSIENT);
          },
          [&](const Text16& text) -> int {
            return sqlite3_bind_text64(stmt, index, text.Bytes.data(),
                                       text.Bytes.size(), SQLITE_TRANSIENT,
                                       SQLITE_UTF16);
          },
      },
      value);
}

thread_local int stepping = 0;

/// Marks the thread as stepping a statement for as long as it lives.
class Stepping final {
 public:
  Stepping() noexcept { ++stepping; }

  Stepping(const Stepping&) = delete;
  Stepping(Stepping&&) = delete;
  auto operator=(const Stepping&) -> Stepping& = delete;
  auto operator=(Stepping&&) -> Stepping& = delete;

  ~Stepping() { --stepping; }
};

[[nodiscard]] auto Step(sqlite3_stmt* stmt) -> int {
  const Stepping marker;
  return sqlite3_step(stmt);
}

[[nodiscard]] auto Step(sqlite3_backup* backup) -> int {
  constexpr int kAllPages = -1;
  const Stepping marker;
  return sqlite3_backup_step(backup, kAllPages);
}

class Statement final {
 public:
  Statement(sqlite3* db, std::string_view sql) {
    const char* tail = nullptr;
    code_ = sqlite3_prepare_v2(db, sql.data(), static_cast<int>(sql.size()),
                               &stmt_, &tail);
    if (code_ == SQLITE_OK && tail != sql.data() + sql.size()) {
      Violation("the harness runs one statement at a time", sql);
    }
  }

  Statement(const Statement&) = delete;
  Statement(Statement&&) = delete;
  auto operator=(const Statement&) -> Statement& = delete;
  auto operator=(Statement&&) -> Statement& = delete;

  ~Statement() { sqlite3_finalize(stmt_); }

  [[nodiscard]] auto Code() const noexcept -> int { return code_; }
  [[nodiscard]] auto Get() const noexcept -> sqlite3_stmt* { return stmt_; }

 private:
  sqlite3_stmt* stmt_ = nullptr;
  int code_;
};

// sqlite fixes the signature of a function's callback.
// NOLINTBEGIN(misc-const-correctness)
void PassThrough(sqlite3_context* context, int /*argc*/, sqlite3_value** argv) {
  sqlite3_result_value(context, argv[0]);
}

/// `value` with a leading byte order mark of either order replaced by U+FFFD.
///
/// sqlite 3.54.1 reads UTF-16 text over 4000 bytes that starts with a mark by
/// dropping the mark, and the other order's mark also makes
/// `sqlite3_column_text16` swap every unit after it. An index over such a
/// value fails `PRAGMA integrity_check`.
void ReplaceBom(sqlite3_context* context, int /*argc*/, sqlite3_value** argv) {
  constexpr char16_t kMark = 0xfeff;
  constexpr char16_t kSwappedMark = 0xfffe;
  constexpr char16_t kReplacement = 0xfffd;
  sqlite3_value* const value = argv[0];
  if (sqlite3_value_type(value) != SQLITE_TEXT) {
    sqlite3_result_value(context, value);
    return;
  }

  const auto* const text =
      static_cast<const char16_t*>(sqlite3_value_text16(value));
  if (text == nullptr) {
    sqlite3_result_error_nomem(context);
    return;
  }

  const int bytes = sqlite3_value_bytes16(value);
  const std::u16string_view units{
      text, static_cast<std::size_t>(bytes) / sizeof(char16_t)};
  if (units.empty() ||
      (units.front() != kMark && units.front() != kSwappedMark)) {
    sqlite3_result_value(context, value);
    return;
  }

  // A failed operator new throws, which can't unwind through sqlite; a failed
  // sqlite3_malloc64 fails the statement with SQLITE_NOMEM.
  auto* const replaced =
      static_cast<char16_t*>(sqlite3_malloc64(static_cast<std::size_t>(bytes)));
  if (replaced == nullptr) {
    sqlite3_result_error_nomem(context);
    return;
  }

  std::ranges::copy(units, replaced);
  *replaced = kReplacement;
  sqlite3_result_text16(context, replaced, bytes, sqlite3_free);
}
/// `fuzz_phrase(seed, size)`: the same `PhraseBytes` for the same arguments.
void Phrase(sqlite3_context* context, int /*argc*/, sqlite3_value** argv) {
  const auto seed = static_cast<std::uint64_t>(sqlite3_value_int64(argv[0]));
  const auto size = static_cast<std::size_t>(sqlite3_value_int64(argv[1]));
  const std::string bytes = PhraseBytes(seed, size);
  sqlite3_result_blob64(context, bytes.data(), bytes.size(), SQLITE_TRANSIENT);
}
// NOLINTEND(misc-const-correctness)

auto RegisterReplaceBom(sqlite3* db, char** /*error*/,
                        const sqlite3_api_routines* /*api*/) -> int {
  constexpr const char* kName = "fuzz_replace_bom";
  constexpr int kFlags = SQLITE_DETERMINISTIC | SQLITE_INNOCUOUS;
  // sqlite calls the implementation whose encoding is closest to the
  // database's, so a UTF-8 database passes every value through.
  const int code =
      sqlite3_create_function_v2(db, kName, 1, SQLITE_UTF8 | kFlags, nullptr,
                                 &PassThrough, nullptr, nullptr, nullptr);
  if (code != SQLITE_OK) {
    return code;
  }

  if (const int phrase = sqlite3_create_function_v2(
          db, "fuzz_phrase", 2, SQLITE_UTF8 | kFlags, nullptr, &Phrase, nullptr,
          nullptr, nullptr);
      phrase != SQLITE_OK) {
    return phrase;
  }

  return sqlite3_create_function_v2(db, kName, 1, SQLITE_UTF16 | kFlags,
                                    nullptr, &ReplaceBom, nullptr, nullptr,
                                    nullptr);
}

}  // namespace

void Violation(std::string_view invariant, std::string_view detail) {
  std::println(stderr, "smolqlite invariant violated: {}\n{}", invariant,
               detail);
  std::abort();
}

auto IsStepping() noexcept -> bool {
  return stepping > 0;
}

auto Literal(const Value& value) -> std::string {
  return std::visit(
      Overloaded{
          [](std::monostate) -> std::string { return "NULL"; },
          [](std::int64_t integer) -> std::string {
            return std::format("{}", integer);
          },
          [](Real real) -> std::string {
            return std::format("{:a}", real.Value);
          },
          [](const Text& text) -> std::string {
            return std::format("text({} bytes, x'{}')", text.Bytes.size(),
                               Hex(text.Bytes));
          },
          [](const Blob& blob) -> std::string {
            return std::format("blob({} bytes, x'{}')", blob.Bytes.size(),
                               Hex(blob.Bytes));
          },
          [](const Text16& text) -> std::string {
            return std::format("text16({} bytes, x'{}')", text.Bytes.size(),
                               Hex(text.Bytes));
          },
      },
      value);
}

auto Literal(std::span<const Row> rows) -> std::string {
  std::string out;
  for (const Row& row : rows) {
    out += '(';
    for (const Value& value : row) {
      out += Literal(value) + ", ";
    }

    out += ")\n";
  }

  return out;
}

auto Outcome::PrimaryCode() const noexcept -> int {
  return static_cast<int>(static_cast<unsigned>(Code) & kPrimaryCodeMask);
}

Connection::Connection(const char* path, const char* vfs) {
  auto opened = TryOpen(path, vfs);
  if (!opened) {
    Violation("a connection opens", opened.error().Message);
  }

  std::swap(db_, (*opened)->db_);
}

Connection::Connection(sqlite3* db) noexcept : db_(db) {}

auto Connection::TryOpen(const char* path, const char* vfs)
    -> std::expected<std::unique_ptr<Connection>, Outcome> {
  constexpr int kFlags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
  sqlite3* db = nullptr;
  if (const int code = sqlite3_open_v2(path, &db, kFlags, vfs);
      code != SQLITE_OK) {
    Outcome failure{
        .Code = code,
        .Message = db == nullptr ? sqlite3_errstr(code) : sqlite3_errmsg(db),
        .Changes = 0,
        .Rows = {},
    };
    sqlite3_close_v2(db);
    return std::unexpected{std::move(failure)};
  }

  sqlite3_extended_result_codes(db, 1);
  return std::unique_ptr<Connection>{new Connection{db}};
}

Connection::~Connection() {
  sqlite3_close_v2(db_);
}

auto Connection::Run(std::string_view sql, std::span<const Value> params,
                     TextEncoding encoding) const -> Outcome {
  const Statement stmt{db_, sql};
  if (stmt.Code() != SQLITE_OK) {
    return {
        .Code = stmt.Code(),
        .Message = sqlite3_errmsg(db_),
        .Changes = 0,
        .Rows = {},
    };
  }

  const auto bound = std::min(
      params.size(),
      static_cast<std::size_t>(sqlite3_bind_parameter_count(stmt.Get())));
  for (const auto& [index, param] :
       std::views::enumerate(params.first(bound))) {
    const int code = Bind(stmt.Get(), static_cast<int>(index) + 1, param);
    if (code == SQLITE_NOMEM) {
      return {
          .Code = code,
          .Message = sqlite3_errstr(code),
          .Changes = 0,
          .Rows = {},
      };
    }

    if (code != SQLITE_OK) {
      Violation("a parameter binds", sqlite3_errstr(code));
    }
  }

  std::vector<Row> rows;
  const int columns = sqlite3_column_count(stmt.Get());
  int code = SQLITE_ROW;
  while ((code = Step(stmt.Get())) == SQLITE_ROW) {
    rows.push_back(std::views::iota(0, columns) |
                   std::views::transform([&](int index) -> Value {
                     return Column(stmt.Get(), index, encoding);
                   }) |
                   std::ranges::to<std::vector>());
  }

  if (code != SQLITE_DONE) {
    return {
        .Code = code,
        .Message = sqlite3_errmsg(db_),
        .Changes = 0,
        .Rows = std::move(rows),
    };
  }

  return {
      .Code = SQLITE_OK,
      .Message = {},
      .Changes = sqlite3_changes64(db_),
      .Rows = std::move(rows),
  };
}

auto Connection::Query(std::string_view sql, TextEncoding encoding) const
    -> std::expected<Cursor, Outcome> {
  sqlite3_stmt* stmt = nullptr;
  const char* tail = nullptr;
  if (const int code = sqlite3_prepare_v2(
          db_, sql.data(), static_cast<int>(sql.size()), &stmt, &tail);
      code != SQLITE_OK) {
    return std::unexpected{Outcome{
        .Code = code,
        .Message = sqlite3_errmsg(db_),
        .Changes = 0,
        .Rows = {},
    }};
  }

  if (tail != sql.data() + sql.size()) {
    sqlite3_finalize(stmt);
    Violation("the harness runs one statement at a time", sql);
  }

  return Cursor{db_, stmt, encoding};
}

auto Cursor::Next() -> std::expected<std::optional<Row>, Outcome> {
  const int code = Step(stmt_.get());
  if (code == SQLITE_DONE) {
    return std::optional<Row>{};
  }

  if (code != SQLITE_ROW) {
    return std::unexpected{Outcome{
        .Code = code,
        .Message = sqlite3_errmsg(db_),
        .Changes = 0,
        .Rows = {},
    }};
  }

  return std::views::iota(0, sqlite3_column_count(stmt_.get())) |
         std::views::transform([this](int index) -> Value {
           return Column(stmt_.get(), index, encoding_);
         }) |
         std::ranges::to<std::vector>();
}

void Connection::Exec(std::string_view sql) const {
  const std::string statements{sql};
  char* error = nullptr;
  if (sqlite3_exec(db_, statements.c_str(), nullptr, nullptr, &error) ==
      SQLITE_OK) {
    return;
  }

  const std::string message = error == nullptr ? "" : error;
  sqlite3_free(error);
  Violation("a harness statement succeeds",
            std::format("{}\n{}", statements, message));
}

auto Connection::BackupTo(const Connection& destination) const -> Outcome {
  sqlite3_backup* backup =
      sqlite3_backup_init(destination.db_, "main", db_, "main");
  if (backup == nullptr) {
    return {
        .Code = sqlite3_extended_errcode(destination.db_),
        .Message = sqlite3_errmsg(destination.db_),
        .Changes = 0,
        .Rows = {},
    };
  }

  const int step = Step(backup);
  const int finish = sqlite3_backup_finish(backup);
  const int code = step == SQLITE_DONE ? finish : step;
  return {
      .Code = code,
      .Message = code == SQLITE_OK ? "" : sqlite3_errmsg(destination.db_),
      .Changes = 0,
      .Rows = {},
  };
}

void Connection::Configure(int option, bool enabled) const {
  if (const int code = sqlite3_db_config(db_, option, enabled ? 1 : 0, nullptr);
      code != SQLITE_OK) {
    Violation("sqlite takes a db config option", sqlite3_errstr(code));
  }
}

auto Connection::IsAutocommit() const noexcept -> bool {
  return sqlite3_get_autocommit(db_) != 0;
}

auto Connection::TriggersEnabled() const noexcept -> bool {
  int enabled = 0;
  sqlite3_db_config(db_, SQLITE_DBCONFIG_ENABLE_TRIGGER, -1, &enabled);
  return enabled != 0;
}

void RegisterExtension() {
  static_cast<void>(TrainedDictionary());
  sqlite3_auto_extension(reinterpret_cast<void (*)()>(&sqlite3_smolqlite_init));
  sqlite3_auto_extension(reinterpret_cast<void (*)()>(&RegisterReplaceBom));
}

}  // namespace smolqlite::fuzz
