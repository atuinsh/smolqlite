#ifndef SQLEXTPP_TESTING_DB_HPP
#define SQLEXTPP_TESTING_DB_HPP

#include <string>
#include <string_view>

struct sqlite3;

namespace sqlextpp::testing {

/// A database on the sqlite linked into the test binary, in memory unless
/// opened by name.
///
/// Opening one points `sqlite3_api` at that sqlite, so sqlextpp works in the
/// test process as it would in a loaded extension.
class Db {
 public:
  Db();

  /// Open `filename`, which may be a `file:` URI.
  ///
  /// @throws std::runtime_error with sqlite's message if opening fails.
  explicit Db(const char* filename);

  Db(const Db&) = delete;
  Db(Db&&) = delete;
  auto operator=(const Db&) -> Db& = delete;
  auto operator=(Db&&) -> Db& = delete;

  ~Db();

  [[nodiscard]] auto Get() const noexcept -> sqlite3*;

  /// Load the extension at `path` through its `entry` point.
  ///
  /// @throws std::runtime_error with sqlite's message if loading fails.
  void Load(const char* path, const char* entry) const;

  /// @throws std::runtime_error with sqlite's message if `sql` fails.
  void Exec(const char* sql) const;

  /// Evaluate `expr` as `SELECT quote(expr)`, so `NULL`, `''` and `X''` stay
  /// distinct.
  ///
  /// @throws std::runtime_error with sqlite's message if evaluation fails.
  [[nodiscard]] auto Eval(std::string_view expr) const -> std::string;

 private:
  sqlite3* db_ = nullptr;
};

}  // namespace sqlextpp::testing

#endif  // SQLEXTPP_TESTING_DB_HPP
