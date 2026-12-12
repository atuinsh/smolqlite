#include <catch2/catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/any_value.hpp"  // IWYU pragma: keep
#include "sqlextpp/sql3/value.hpp"      // IWYU pragma: keep

namespace sqlextpp {
struct Context;
struct EncodedTextView;
}  // namespace sqlextpp

namespace {

template <typename Signature>
struct Fn;

template <typename R, typename... Args>
struct Fn<R(Args...)> {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "fn";

  auto operator()(Args... /*args*/) const -> R { return R(); }
};

template <std::size_t N, typename = std::make_index_sequence<N>>
struct WithArity;

template <std::size_t N, std::size_t... Is>
struct WithArity<N, std::index_sequence<Is...>>
    : Fn<std::int64_t(decltype(static_cast<void>(Is), std::int64_t{})...)> {};

template <std::size_t N>
struct NamedWithLength : Fn<void()> {
  static constexpr std::array<char, N + 1> kStorage =
      [] -> std::array<char, N + 1> {
    std::array<char, N + 1> name{};
    std::fill_n(name.begin(), N, 'x');
    return name;
  }();
  static constexpr const char* kName = kStorage.data();
};

struct Stateful : Fn<void()> {
  std::int64_t State = 0;
};

struct Unnamed {
  [[maybe_unused]] static constexpr sqlextpp::FunctionFlags kFunctionFlags{};

  auto operator()() const -> std::int64_t { return 0; }
};

struct Unflagged {
  static constexpr auto kName = "unflagged";

  auto operator()() const -> std::int64_t { return 0; }
};

struct InnocuousAndDirectOnly : Fn<void()> {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{
      .Innocuous = true,
      .DirectOnly = true,
  };
};

struct NonConstCall {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "non_const_call";

  auto operator()() -> std::int64_t { return 0; }
};

struct Overloaded {
  static constexpr sqlextpp::FunctionFlags kFunctionFlags{};
  static constexpr auto kName = "overloaded";

  auto operator()() const -> std::int64_t { return 0; }
  auto operator()(std::int64_t value) const -> std::int64_t { return value; }
};

struct DerivedVariant : std::variant<std::int64_t, std::string_view> {
  using variant::variant;
};

struct DerivedUnsupportedVariant : std::variant<std::int64_t, float> {
  using variant::variant;
};

}  // namespace

TEMPLATE_TEST_CASE(
    "Function accepts a stateless, named const call over SQL "
    "types",
    "", Fn<void()>,
    (Fn<std::int64_t(std::int8_t, std::uint16_t, std::int32_t, std::uint64_t)>),
    (Fn<double(sqlextpp::Context&, double)>), Fn<std::string(std::string_view)>,
    Fn<std::optional<std::string_view>(std::optional<std::int64_t>)>,
    Fn<std::span<const std::byte>(sqlextpp::AnyValue)>,
    Fn<sqlextpp::AnyValue(std::optional<sqlextpp::AnyValue>)>,
    Fn<sqlextpp::EncodedTextView(sqlextpp::Value)>,
    (Fn<std::variant<std::int64_t, std::string_view>()>), Fn<DerivedVariant()>,
    NamedWithLength<255>, WithArity<127>) {
  STATIC_REQUIRE(sqlextpp::Function<TestType>);
}

TEMPLATE_TEST_CASE("Function rejects a type sqlite cannot call", "", Stateful,
                   Unnamed, Unflagged, NamedWithLength<256>,
                   InnocuousAndDirectOnly, NonConstCall, Overloaded,
                   Fn<std::int64_t(bool)>, Fn<std::int64_t(char)>,
                   Fn<std::int64_t(float)>, Fn<std::int64_t(std::string)>,
                   Fn<std::int64_t(std::optional<sqlextpp::Value>)>,
                   (Fn<std::int64_t(std::int64_t, sqlextpp::Context&)>),
                   Fn<int()>, (Fn<std::variant<std::int64_t, float>()>),
                   Fn<DerivedUnsupportedVariant()>, WithArity<128>) {
  STATIC_REQUIRE_FALSE(sqlextpp::Function<TestType>);
}
