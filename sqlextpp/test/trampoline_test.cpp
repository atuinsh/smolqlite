#include <catch2/catch_amalgamated.hpp>

#include <sqlite3ext.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>

#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/query.hpp"
#include "sqlextpp/sql3/sqlite3.hpp"
#include "sqlextpp/sql3/string.hpp"
#include "sqlextpp/sql3/value.hpp"
#include "sqlextpp/testing/db.hpp"

namespace {

struct EchoU16 {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "echo_u16";

  auto operator()(std::uint16_t value) const -> std::int64_t { return value; }
};

struct Third {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "third";

  auto operator()(std::int64_t /*first*/, double /*second*/,
                  std::string_view third) const -> std::string_view {
    return third;
  }
};

struct EchoReal {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "echo_real";

  auto operator()(double value) const -> double { return value; }
};

struct EchoText {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "echo_text";

  auto operator()(std::string_view value) const -> std::string_view {
    return value;
  }
};

struct EmptyText {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "empty_text";

  auto operator()() const -> std::string_view { return {}; }
};

struct EchoBlob {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "echo_blob";

  auto operator()(std::span<const std::byte> value) const
      -> std::span<const std::byte> {
    return value;
  }
};

struct AsUtf16le {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "as_utf16le";

  auto operator()(std::span<const std::byte> bytes) const
      -> sqlextpp::EncodedTextView {
    return {.Bytes = bytes, .Encoding = sqlextpp::TextEncoding::kUtf16le};
  }
};

struct EchoValue {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "echo_value";

  auto operator()(sqlextpp::Value value) const -> sqlextpp::Value {
    return value;
  }
};

struct EchoOptionalText {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "echo_optional_text";

  auto operator()(std::optional<std::string_view> value) const
      -> std::optional<std::string_view> {
    return value;
  }
};

struct KindName {
  auto operator()(std::int64_t /*integer*/) const -> std::string_view {
    return "integer";
  }

  auto operator()(double /*real*/) const -> std::string_view { return "real"; }

  auto operator()(std::string_view /*text*/) const -> std::string_view {
    return "text";
  }

  auto operator()(std::span<const std::byte> /*blob*/) const
      -> std::string_view {
    return "blob";
  }
};

struct Kind {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "kind";

  auto operator()(sqlextpp::AnyValue value) const -> std::string_view {
    return std::visit(KindName{}, value);
  }
};

struct ThrowsBadAlloc {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "throws_bad_alloc";

  auto operator()() const -> std::int64_t { throw std::bad_alloc{}; }
};

struct ThrowsRuntimeError {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "throws_runtime_error";

  auto operator()() const -> std::int64_t { throw std::runtime_error{"boom"}; }
};

struct ThrowsInt {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "throws_int";

  // NOLINTNEXTLINE(bugprone-std-exception-baseclass)
  auto operator()() const -> std::int64_t { throw 1; }
};

struct ExecDuplicate {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "exec_duplicate";

  void operator()(sqlextpp::Context& ctx) const {
    ctx.Db().Exec("INSERT INTO t VALUES (1)");
  }
};

struct StepDuplicate {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "step_duplicate";

  void operator()(sqlextpp::Context& ctx) const {
    auto insert = ctx.Db().Prepare("INSERT INTO t VALUES (1)");
    insert.Open().Exec();
  }
};

template <sqlextpp::Function... Fs>
void Register(const sqlextpp::testing::Db& db) {
  sqlextpp::Sqlite3 sqlite{db.Get()};
  (sqlite.CreateFunction<Fs>(), ...);
}

void RegisterAll(const sqlextpp::testing::Db& db) {
  Register<EchoU16, Third, EchoReal, EchoText, EmptyText, EchoBlob, AsUtf16le,
           EchoValue, EchoOptionalText, Kind, ThrowsBadAlloc,
           ThrowsRuntimeError, ThrowsInt>(db);
}

}  // namespace

TEST_CASE("functions convert SQL arguments and results") {
  const auto [expr, quoted] =
      GENERATE(table<std::string_view, std::string_view>({
          {"echo_u16(0)", "0"},
          {"echo_u16(65535)", "65535"},
          {"third(1, 2.0, 'c')", "'c'"},
          {"echo_real(1.5)", "1.5"},
          {"echo_text('abc')", "'abc'"},
          {"echo_text('')", "''"},
          {"empty_text()", "''"},
          {"echo_blob(X'00FF')", "X'00FF'"},
          {"echo_blob(X'')", "X''"},
          {"echo_optional_text(NULL)", "NULL"},
          {"echo_optional_text('a')", "'a'"},
          {"kind(1)", "'integer'"},
          {"kind(1.5)", "'real'"},
          {"kind('a')", "'text'"},
          {"kind(X'00')", "'blob'"},
      }));
  const sqlextpp::testing::Db db;
  RegisterAll(db);
  CHECK(db.Eval(expr) == quoted);
}

TEST_CASE("a function returns values in their own encoding") {
  const auto [encoding, expr,
              quoted] = GENERATE(table<std::string_view, std::string_view,
                                       std::string_view>({
      {"UTF-8", "as_utf16le(X'68006900')", "'hi'"},
      {"UTF-8", "as_utf16le(X'')", "''"},
      {"UTF-16le", "hex(CAST(as_utf16le(X'00D84100') AS BLOB))", "'00D84100'"},
      {"UTF-16be", "hex(CAST(as_utf16le(X'68006900') AS BLOB))", "'00680069'"},
      {"UTF-16le", "hex(CAST(as_utf16le(X'FFFE4100') AS BLOB))", "'FFFE4100'"},
      {"UTF-16le", "hex(CAST(as_utf16le(X'FEFF4100') AS BLOB))", "'FEFF4100'"},
      {"UTF-16le", "hex(CAST(as_utf16le(X'FFFE') AS BLOB))", "'FFFE'"},
      {"UTF-16le",
       "hex(CAST(echo_value(CAST(X'00D84100' AS TEXT)) AS "
       "BLOB))",
       "'00D84100'"},
      {"UTF-8", "echo_value(NULL)", "NULL"},
      {"UTF-8", "echo_value(1.5)", "1.5"},
      {"UTF-8", "echo_value(X'01')", "X'01'"},
  }));
  CAPTURE(encoding, expr);
  const sqlextpp::testing::Db db;
  db.Exec(std::format("PRAGMA encoding = '{}'", encoding).c_str());
  RegisterAll(db);
  CHECK(db.Eval(expr) == quoted);
}

TEST_CASE("functions reject an argument, naming its position and the problem") {
  const auto [expr, message] =
      GENERATE(table<std::string_view, std::string_view>({
          {"echo_u16(65536)", "argument 1: 65536 out of range [0, 65535]"},
          {"echo_u16(-1)", "argument 1: -1 out of range [0, 65535]"},
          {"echo_u16('1')", "argument 1: expected INTEGER, got TEXT"},
          {"echo_u16(1.0)", "argument 1: expected INTEGER, got REAL"},
          {"echo_u16(X'01')", "argument 1: expected INTEGER, got BLOB"},
          {"echo_u16(NULL)", "argument 1: expected INTEGER, got NULL"},
          {"echo_text(1)", "argument 1: expected TEXT, got INTEGER"},
          {"kind(NULL)", "argument 1: expected a non-NULL value, got NULL"},
          {"third(1, 2, 'c')", "argument 2: expected REAL, got INTEGER"},
          {"third(1, 2.0, 3)", "argument 3: expected TEXT, got INTEGER"},
      }));
  const sqlextpp::testing::Db db;
  RegisterAll(db);
  CHECK_THROWS_WITH(db.Eval(expr), std::string{message});
}

TEST_CASE("a function's exception becomes the statement's error") {
  const auto [expr, message] =
      GENERATE(table<std::string_view, std::string_view>({
          {"throws_bad_alloc()", "out of memory"},
          {"throws_runtime_error()", "boom"},
          {"throws_int()",
           "unhandled exception. why are you throwing non-exceptions? evil."},
      }));
  const sqlextpp::testing::Db db;
  RegisterAll(db);
  CHECK_THROWS_WITH(db.Eval(expr), std::string{message});
}

TEST_CASE("a function's failed statement keeps sqlite's error code") {
  const std::string_view expr =
      GENERATE("exec_duplicate()", "step_duplicate()");
  CAPTURE(expr);
  const sqlextpp::testing::Db db;
  Register<ExecDuplicate, StepDuplicate>(db);
  db.Exec("CREATE TABLE t (x PRIMARY KEY); INSERT INTO t VALUES (1)");

  CHECK_THROWS_WITH(db.Eval(expr), "UNIQUE constraint failed: t.x");
  CHECK(sqlite3_extended_errcode(db.Get()) == SQLITE_CONSTRAINT_PRIMARYKEY);
}
