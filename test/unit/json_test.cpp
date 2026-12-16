#include <catch2/catch_amalgamated.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "smolqlite/json.hpp"

using smolqlite::json::Array;
using smolqlite::json::Document;
using smolqlite::json::Error;
using smolqlite::json::Member;
using smolqlite::json::Object;
using smolqlite::json::Value;

namespace {

auto Nth(const Array& array, std::ptrdiff_t index) -> Value {
  return *std::ranges::next(array.begin(), index);
}

}  // namespace

TEST_CASE("Document::Parse rejects malformed JSON, naming the byte") {
  const auto [json, message] =
      GENERATE(table<std::string_view, std::string_view>({
          {"", "invalid JSON: input is empty"},
          {"{", "invalid JSON at byte 1: unexpected end of data"},
          {"[1,]", "invalid JSON at byte 2: trailing comma is not allowed"},
          {"{} x", "invalid JSON at byte 3: unexpected content after document"},
      }));
  CAPTURE(json);
  REQUIRE_THROWS_MATCHES(Document::Parse(json), Error,
                         Catch::Matchers::Message(std::string{message}));
}

TEST_CASE("Document::Parse reads only the bytes in the view") {
  const std::string_view json = std::string_view{"[1]]"}.substr(0, 3);
  CHECK(Document::Parse(json).Root<Array>().Size() == 1);
}

TEST_CASE("Value::As<std::uint64_t> accepts the whole unsigned 64-bit range") {
  const auto [json, expected] =
      GENERATE(table<std::string_view, std::uint64_t>({
          {"0", 0},
          {"9223372036854775808", 9223372036854775808U},
          {"18446744073709551615", std::numeric_limits<std::uint64_t>::max()},
      }));
  CAPTURE(json);
  CHECK(Document::Parse(json).Root<std::uint64_t>() == expected);
}

TEST_CASE("Value::As<std::uint64_t> rejects anything else") {
  const auto [json, message] =
      GENERATE(table<std::string_view, std::string_view>({
          {"18446744073709551616",
           "expected a 64-bit integer, got 18446744073709551616"},
          {"-18446744073709551616",
           "expected a 64-bit integer, got -18446744073709551616"},
          {"-1", "expected a non-negative integer, got -1"},
          {"1.5", "expected an integer"},
          {"1e3", "expected an integer"},
          {R"("1")", "expected an integer"},
          {"true", "expected an integer"},
          {"null", "expected an integer"},
      }));
  CAPTURE(json);
  const Document doc = Document::Parse(json);
  REQUIRE_THROWS_MATCHES(doc.Root<std::uint64_t>(), Error,
                         Catch::Matchers::Message(std::string{message}));
}

TEST_CASE("Value::As<std::string> keeps embedded NUL bytes") {
  CHECK(Document::Parse(R"("a\u0000b")").Root<std::string>() ==
        std::string_view{"a\0b", 3});
}

TEST_CASE("errors name the path to the offending value") {
  using Reach = std::function<void(const Document&)>;
  const auto [json, reach, message] =
      GENERATE(table<std::string_view, Reach, std::string_view>({
          {R"({"a":{"b":[0,{"c":1}]}})",
           [](const Document& doc) -> void {
             const auto array =
                 doc.Root<Object>().Field<Object>("a").Field<Array>("b");
             static_cast<void>(
                 Nth(array, 1).As<Object>().Field<std::string>("c"));
           },
           "a.b[1].c: expected a string"},
          {R"([[0,"x"]])",
           [](const Document& doc) -> void {
             const auto inner = Nth(doc.Root<Array>(), 0).As<Array>();
             static_cast<void>(Nth(inner, 1).As<std::uint64_t>());
           },
           "[0][1]: expected an integer"},
          {R"({"a":{}})",
           [](const Document& doc) -> void {
             const auto object = doc.Root<Object>().Field<Object>("a");
             static_cast<void>(object.Field<std::string>("b"));
           },
           R"(a: missing key "b")"},
          {R"({"a":[{"b":1},{"b":1,"b":2}]})",
           [](const Document& doc) -> void {
             const auto array = doc.Root<Object>().Field<Array>("a");
             static_cast<void>(
                 Nth(array, 1).As<Object>().Field<std::uint64_t>("b"));
           },
           R"(a[1]: duplicate key "b")"},
      }));
  CAPTURE(json);
  const Document doc = Document::Parse(json);
  REQUIRE_THROWS_MATCHES(reach(doc), Error,
                         Catch::Matchers::Message(std::string{message}));
}

TEST_CASE("duplicate keys survive iteration and leave other lookups alone") {
  const Document doc = Document::Parse(R"({"a":1,"a":2,"b":3})");
  const auto root = doc.Root<Object>();
  const auto keys =
      root |
      std::views::transform(
          [](const Member& member) -> std::string_view { return member.Key; }) |
      std::ranges::to<std::vector>();
  CHECK(keys == std::vector<std::string_view>{"a", "a", "b"});
  CHECK(root.Field<std::uint64_t>("b") == 3);
}

TEST_CASE("Field<std::optional<T>> is empty only when the key is absent") {
  const auto [key, expected] =
      GENERATE(table<std::string_view, std::optional<std::uint64_t>>({
          {"a", 1},
          {"b", std::nullopt},
      }));
  const Document doc = Document::Parse(R"({"a":1})");
  CHECK(doc.Root<Object>().Field<std::optional<std::uint64_t>>(key) ==
        expected);
}

TEST_CASE("Field<std::optional<T>> rejects a present value of the wrong type") {
  const auto json =
      GENERATE(as<std::string_view>{}, R"({"a":null})", R"({"a":"1"})");
  CAPTURE(json);
  const Document doc = Document::Parse(json);
  REQUIRE_THROWS_MATCHES(
      doc.Root<Object>().Field<std::optional<std::uint64_t>>("a"), Error,
      Catch::Matchers::Message("a: expected an integer"));
}

TEST_CASE("post-increment preserves array positions in nested object paths") {
  const auto doc = Document::Parse(R"({"items":[{"a":1,"b":2},{}]})");
  const auto items = doc.Root<Object>().Field<Array>("items");
  auto item = items.begin();
  const auto first = (*item++).As<Object>();
  CHECK(first.Path() == "items[0]");
  CHECK((*item).As<Object>().Path() == "items[1]");
  auto member = first.begin();
  CHECK((*member).Key == "a");
  member++;
  CHECK((*member).Key == "b");
  member++;
  CHECK(member == first.end());
}

TEST_CASE("Writer rejects invalid UTF-8 in a JSON string") {
  smolqlite::json::Writer writer;
  CHECK_THROWS_WITH(writer.Write(writer.String("bad\xff")),
                    Catch::Matchers::ContainsSubstring("cannot write JSON:"));
}
