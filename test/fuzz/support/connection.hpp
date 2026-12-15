#ifndef SMOLQLITE_FUZZ_CONNECTION_HPP
#define SMOLQLITE_FUZZ_CONNECTION_HPP

#include <sqlite3.h>

#include <bit>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace smolqlite::fuzz {

/// Report a broken invariant on stderr and abort, so the fuzzer keeps the
/// input.
[[noreturn]] void Violation(std::string_view invariant,
                            std::string_view detail);

struct Real {
  double Value;

  /// Orders bit patterns, so `-0.0` and `0.0` differ.
  [[nodiscard]] friend auto operator<=>(Real lhs, Real rhs) noexcept
      -> std::strong_ordering {
    return std::bit_cast<std::uint64_t>(lhs.Value) <=>
           std::bit_cast<std::uint64_t>(rhs.Value);
  }

  [[nodiscard]] friend auto operator==(Real lhs, Real rhs) noexcept -> bool {
    return std::is_eq(lhs <=> rhs);
  }
};

struct Text {
  std::string Bytes;

  [[nodiscard]] friend auto operator<=>(const Text&, const Text&) = default;
};

struct Blob {
  std::string Bytes;

  [[nodiscard]] friend auto operator<=>(const Blob&, const Blob&) = default;
};

/// Text to bind as native-endian UTF-16, which may hold lone surrogates.
struct Text16 {
  std::string Bytes;

  [[nodiscard]] friend auto operator<=>(const Text16&, const Text16&) = default;
};

using Value =
    std::variant<std::monostate, std::int64_t, Real, Text, Blob, Text16>;
using Row = std::vector<Value>;

[[nodiscard]] auto Literal(const Value& value) -> std::string;
[[nodiscard]] auto Literal(std::span<const Row> rows) -> std::string;

/// How `Connection::Run` reads `TEXT` results: `kUtf16` keeps the UTF-16 bytes
/// of a UTF-16 database, so a lossy round trip through UTF-8 shows.
enum class TextEncoding : std::uint8_t { kUtf8, kUtf16 };

struct Outcome {
  int Code;
  std::string Message;
  std::int64_t Changes;
  std::vector<Row> Rows;

  [[nodiscard]] auto Ok() const noexcept -> bool { return Code == SQLITE_OK; }
  [[nodiscard]] auto PrimaryCode() const noexcept -> int;
};

/// A query stepped a row at a time, so other statements can run between its
/// rows.
class Cursor final {
 public:
  /// The next row, `std::nullopt` once the query is done, or why it failed.
  [[nodiscard]] auto Next() -> std::expected<std::optional<Row>, Outcome>;

 private:
  friend class Connection;

  // IWYU pragma: no_forward_declare smolqlite::fuzz::Cursor::Finalize
  struct Finalize {
    void operator()(sqlite3_stmt* stmt) const noexcept {
      sqlite3_finalize(stmt);
    }
  };

  Cursor(sqlite3* db, sqlite3_stmt* stmt, TextEncoding encoding) noexcept
      : db_(db), stmt_(stmt), encoding_(encoding) {}

  sqlite3* db_;
  std::unique_ptr<sqlite3_stmt, Finalize> stmt_;
  TextEncoding encoding_;
};

class Connection final {
 public:
  explicit Connection(const char* path, const char* vfs = nullptr);

  /// Open `path`, or say why sqlite could not.
  [[nodiscard]] static auto TryOpen(const char* path, const char* vfs)
      -> std::expected<std::unique_ptr<Connection>, Outcome>;

  Connection(const Connection&) = delete;
  Connection(Connection&&) = delete;
  auto operator=(const Connection&) -> Connection& = delete;
  auto operator=(Connection&&) -> Connection& = delete;

  ~Connection();

  /// Run one statement to completion; failures come back in the `Outcome`.
  [[nodiscard]] auto Run(std::string_view sql,
                         std::span<const Value> params = {},
                         TextEncoding encoding = TextEncoding::kUtf8) const
      -> Outcome;

  /// Prepare one query to step with `Cursor::Next`.
  [[nodiscard]] auto Query(std::string_view sql,
                           TextEncoding encoding = TextEncoding::kUtf8) const
      -> std::expected<Cursor, Outcome>;

  /// Run statements that must succeed, calling `Violation` if they do not.
  void Exec(std::string_view sql) const;

  /// Copy this connection's main database over `destination`'s with the
  /// online backup API.
  [[nodiscard]] auto BackupTo(const Connection& destination) const -> Outcome;

  /// Set a boolean `SQLITE_DBCONFIG_*` option, calling `Violation` if sqlite
  /// refuses.
  void Configure(int option, bool enabled) const;

  [[nodiscard]] auto IsAutocommit() const noexcept -> bool;
  [[nodiscard]] auto TriggersEnabled() const noexcept -> bool;

 private:
  explicit Connection(sqlite3* db) noexcept;

  sqlite3* db_ = nullptr;
};

/// Whether this thread is inside a statement `Connection::Run` steps, where
/// smolqlite reports an allocation failure as `SQLITE_NOMEM`.
[[nodiscard]] auto IsStepping() noexcept -> bool;

/// Register smolqlite with every connection opened afterwards, along with
/// `fuzz_replace_bom(value)`: in a UTF-16 database, `value` with a leading
/// byte order mark replaced by U+FFFD, and otherwise `value` unchanged.
///
/// Initializes sqlite, so allocator hooks must be installed first.
void RegisterExtension();

}  // namespace smolqlite::fuzz

#endif  // SMOLQLITE_FUZZ_CONNECTION_HPP
