#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "fuzz/connection.hpp"
#include "smolqlite/fxns/column.hpp"
#include "smolqlite/tier.hpp"
#include "sqlextpp/exception.hpp"
#include "sqlextpp/sql3/identifier.hpp"

namespace {

using Options = smolqlite::fxns::MergeColumn::Options;
using smolqlite::Tier;

constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();
constexpr std::uint64_t kMaxIdleTimeMs =
    std::numeric_limits<std::int64_t>::max();
constexpr int kRareOdds = 16;

/// What `Options::FromJson` must do with a generated document, worst last.
enum class Verdict : std::uint8_t { kAccept, kUnsure, kReject };

/// Generated JSON text and what the parser must make of it.
struct Piece {
  std::string Json;
  Verdict Expect;
};

/// A string as JSON spells it and the value it decodes to.
struct Name {
  std::string_view Value;
  std::string_view Json;
  Verdict Expect;
};

constexpr std::array kNames = {
    Name{.Value = "grp", .Json = R"("grp")", .Expect = Verdict::kAccept},
    Name{.Value = "ord", .Json = R"("ord")", .Expect = Verdict::kAccept},
    Name{.Value = "rowid", .Json = R"("rowid")", .Expect = Verdict::kAccept},
    Name{.Value = "", .Json = R"("")", .Expect = Verdict::kAccept},
    Name{
        .Value = R"(say "hi")",
        .Json = R"("say \"hi\"")",
        .Expect = Verdict::kAccept,
    },
    Name{
        .Value = R"(back\slash)",
        .Json = R"("back\\slash")",
        .Expect = Verdict::kAccept,
    },
    Name{
        .Value = "tab\there",
        .Json = R"("tab\there")",
        .Expect = Verdict::kAccept,
    },
    Name{.Value = "a", .Json = R"("a")", .Expect = Verdict::kAccept},
    Name{.Value = "ünï", .Json = "\"ünï\"", .Expect = Verdict::kAccept},
    Name{.Value = "ünï", .Json = R"("ünï")", .Expect = Verdict::kAccept},
    Name{.Value = "\U0001F600", .Json = R"("😀")", .Expect = Verdict::kAccept},
    Name{.Value = "", .Json = R"("a\u0000b")", .Expect = Verdict::kReject},
    Name{.Value = "", .Json = R"("\ud800")", .Expect = Verdict::kUnsure},
    Name{.Value = "", .Json = "\"\xff\"", .Expect = Verdict::kUnsure},
    Name{.Value = "", .Json = "1", .Expect = Verdict::kReject},
    Name{.Value = "", .Json = "null", .Expect = Verdict::kReject},
    Name{.Value = "", .Json = "[]", .Expect = Verdict::kReject},
    Name{.Value = "", .Json = R"({"a": "b"})", .Expect = Verdict::kReject},
};

/// A generated field: its JSON and, when the parser must accept it, its value.
template <typename T>
struct Field {
  Piece Text;
  std::optional<T> Value;
};

[[nodiscard]] auto Worse(Verdict lhs, Verdict rhs) -> Verdict {
  return std::max(lhs, rhs);
}

template <typename T, std::size_t N>
[[nodiscard]] auto Pick(FuzzedDataProvider& fdp, const std::array<T, N>& from)
    -> const T& {
  return from.at(fdp.ConsumeIntegralInRange<std::size_t>(0, N - 1));
}

[[nodiscard]] auto Space(FuzzedDataProvider& fdp) -> std::string_view {
  constexpr std::array<std::string_view, 5> kSpaces = {
      "", "", " ", "\n\t", "\r\n ",
  };
  return Pick(fdp, kSpaces);
}

[[nodiscard]] auto Escaped(std::string_view text) -> std::string {
  constexpr unsigned char kLastControl = 0x1f;
  std::string json = "\"";
  for (const char byte : text) {
    const auto code = static_cast<unsigned char>(byte);
    if (byte == '"' || byte == '\\') {
      json += '\\';
      json += byte;
    } else if (code <= kLastControl) {
      json += std::format("\\u{:04x}", code);
    } else {
      json += byte;
    }
  }

  return json + "\"";
}

[[nodiscard]] auto Identifier(FuzzedDataProvider& fdp)
    -> Field<sqlextpp::Identifier> {
  constexpr std::size_t kMaxNameBytes = 24;
  constexpr char kFirstPrintable = ' ';
  constexpr char kLastPrintable = '~';
  constexpr int kChoices = 8;
  switch (fdp.ConsumeIntegralInRange(0, kChoices - 1)) {
    case 0: {
      const std::string name = fdp.ConsumeRandomLengthString(kMaxNameBytes);
      // Arbitrary bytes may not be UTF-8, which is the parser's to judge.
      return {
          .Text =
              {
                  .Json = Escaped(name),
                  .Expect =
                      name.contains('\0') ? Verdict::kReject : Verdict::kUnsure,
              },
          .Value = std::nullopt,
      };
    }
    case 1:
    case 2:
    case 3: {
      std::string name = fdp.ConsumeRandomLengthString(kMaxNameBytes);
      for (char& byte : name) {
        byte = static_cast<char>(kFirstPrintable +
                                 (static_cast<unsigned char>(byte) %
                                  (kLastPrintable - kFirstPrintable + 1)));
      }

      return {
          .Text = {.Json = Escaped(name), .Expect = Verdict::kAccept},
          .Value = sqlextpp::Identifier{name},
      };
    }
    default:
      break;
  }

  const Name& name = Pick(fdp, kNames);
  return {
      .Text = {.Json = std::string{name.Json}, .Expect = name.Expect},
      .Value =
          name.Expect == Verdict::kAccept
              ? std::optional{sqlextpp::Identifier{std::string{name.Value}}}
              : std::nullopt,
  };
}

/// An integer field the parser accepts between `min` and `max`, drawn at or
/// above `floor` when it is in range.
[[nodiscard]] auto Integer(FuzzedDataProvider& fdp, std::uint64_t min,
                           std::uint64_t max, std::uint64_t floor)
    -> Field<std::uint64_t> {
  const auto accepted = [](std::uint64_t value) -> Field<std::uint64_t> {
    return {
        .Text = {.Json = std::format("{}", value), .Expect = Verdict::kAccept},
        .Value = value,
    };
  };
  const auto refused = [](std::string json) -> Field<std::uint64_t> {
    return {
        .Text = {.Json = std::move(json), .Expect = Verdict::kReject},
        .Value = std::nullopt,
    };
  };

  enum class Edge : std::uint8_t {
    kMin,
    kMax,
    kBelowMin,
    kAboveMax,
    kFraction,
    kExponent,
    kPointZero,
    kLeadingZeros,
    kQuoted,
    kLiteral,
    kNegativeZero,
  };
  constexpr int kEdges = static_cast<int>(Edge::kNegativeZero) + 1;
  const int choice = fdp.ConsumeIntegralInRange(0, 4 * kEdges);
  if (choice >= kEdges) {
    return accepted(
        fdp.ConsumeIntegralInRange(std::clamp(floor, min, max), max));
  }

  switch (static_cast<Edge>(choice)) {
    case Edge::kMin:
      return accepted(min);
    case Edge::kMax:
      return accepted(max);
    case Edge::kBelowMin:
      return min == 0 ? refused("-1") : refused(std::format("{}", min - 1));
    case Edge::kAboveMax:
      return max == kMaxU64 ? refused("18446744073709551616")
                            : refused(std::format("{}", max + 1));
    case Edge::kFraction:
      return refused("1.5");
    case Edge::kExponent:
      return refused("1e3");
    case Edge::kPointZero:
      return refused(std::format("{}.0", min));
    case Edge::kLeadingZeros:
      return refused("007");
    case Edge::kQuoted:
      return refused(R"("4096")");
    case Edge::kLiteral:
      return refused(fdp.ConsumeBool() ? "null" : "true");
    case Edge::kNegativeZero:
      return {
          .Text = {.Json = "-0", .Expect = Verdict::kUnsure},
          .Value = std::nullopt,
      };
  }

  std::unreachable();
}

/// Join `members` into an object in an order the input picks, perhaps with
/// an unknown key or a known key twice.
[[nodiscard]] auto Object(FuzzedDataProvider& fdp,
                          std::vector<std::pair<std::string, Piece>> members)
    -> Piece {
  Verdict expect = Verdict::kAccept;
  if (fdp.ConsumeIntegralInRange(0, kRareOdds - 1) == 0) {
    members.emplace_back(R"("extra")",
                         Piece{.Json = "1", .Expect = Verdict::kReject});
  }

  if (!members.empty() && fdp.ConsumeIntegralInRange(0, kRareOdds - 1) == 0) {
    auto twice = members.front();
    twice.second.Expect = Verdict::kReject;
    members.push_back(std::move(twice));
  }

  for (std::size_t index = 0; index < members.size(); ++index) {
    std::swap(members.at(index), members.at(fdp.ConsumeIntegralInRange(
                                     index, members.size() - 1)));
  }

  std::string json = "{";
  for (const auto& [index, member] : std::views::enumerate(members)) {
    const auto& [key, value] = member;
    json += std::format("{}{}{}:{}{}{}", index == 0 ? "" : ",", Space(fdp), key,
                        Space(fdp), value.Json, Space(fdp));
    expect = Worse(expect, value.Expect);
  }

  return {.Json = json + "}", .Expect = expect};
}

/// A key as JSON spells it, sometimes with an escape that decodes to it.
[[nodiscard]] auto Key(FuzzedDataProvider& fdp, std::string_view key)
    -> std::string {
  constexpr int kEscapeOdds = 8;
  if (fdp.ConsumeIntegralInRange(0, kEscapeOdds - 1) == 0) {
    return std::format(R"("\u{:04x}{}")", key.front(), key.substr(1));
  }

  return std::format(R"("{}")", key);
}

[[nodiscard]] auto TierObject(FuzzedDataProvider& fdp, const Tier* previous)
    -> Field<Tier> {
  const std::uint64_t idle_floor =
      previous == nullptr
          ? 0
          : static_cast<std::uint64_t>(previous->IdleTime.count()) + 1;
  const std::uint64_t chunk_floor =
      previous == nullptr ? 0 : previous->ChunkSizeBytes;
  const auto idle = Integer(fdp, 0, kMaxIdleTimeMs, idle_floor);
  const auto chunk =
      Integer(fdp, Tier::kMinSizeBytes, Tier::kMaxSizeBytes, chunk_floor);
  const auto level =
      Integer(fdp, Tier::kMinLevel, Tier::kMaxLevel, Tier::kMinLevel);

  std::vector<std::pair<std::string, Piece>> members;
  Verdict missing = Verdict::kAccept;
  for (const auto& [key, field] : {
           std::pair{std::string_view{"idle_time_ms"}, &idle},
           std::pair{std::string_view{"chunk_size_bytes"}, &chunk},
           std::pair{std::string_view{"level"}, &level},
       }) {
    if (fdp.ConsumeIntegralInRange(0, kRareOdds - 1) == 0) {
      missing = Verdict::kReject;
      continue;
    }

    members.emplace_back(Key(fdp, key), field->Text);
  }

  Piece object = Object(fdp, std::move(members));
  object.Expect = Worse(object.Expect, missing);
  if (object.Expect != Verdict::kAccept || !idle.Value || !chunk.Value ||
      !level.Value) {
    return {.Text = std::move(object), .Value = std::nullopt};
  }

  return {
      .Text = std::move(object),
      .Value =
          Tier{
              .IdleTime =
                  std::chrono::milliseconds{
                      static_cast<std::chrono::milliseconds::rep>(
                          idle.Value.value())},
              .ChunkSizeBytes = static_cast<std::size_t>(chunk.Value.value()),
              .Level = static_cast<std::int8_t>(level.Value.value()),
          },
  };
}

[[nodiscard]] auto Tiers(FuzzedDataProvider& fdp) -> Field<std::vector<Tier>> {
  if (fdp.ConsumeIntegralInRange(0, kRareOdds - 1) == 0) {
    return {
        .Text = {.Json = R"({"level": 1})", .Expect = Verdict::kReject},
        .Value = std::nullopt,
    };
  }

  const auto count =
      fdp.ConsumeIntegralInRange<std::size_t>(0, Options::kMaxTiers + 1);
  std::vector<Tier> tiers;
  std::string json = "[";
  Verdict expect = count == 0 || count > Options::kMaxTiers ? Verdict::kReject
                                                            : Verdict::kAccept;
  for (std::size_t index = 0; index < count; ++index) {
    const auto tier = TierObject(
        fdp, tiers.empty() || tiers.size() != index ? nullptr : &tiers.back());
    json += std::format("{}{}{}", index == 0 ? "" : ",", Space(fdp),
                        tier.Text.Json);
    expect = Worse(expect, tier.Text.Expect);
    if (tier.Value) {
      tiers.push_back(*tier.Value);
    }
  }

  if (expect != Verdict::kAccept) {
    return {
        .Text = {.Json = json + "]", .Expect = expect},
        .Value = std::nullopt,
    };
  }

  const bool ordered = std::ranges::all_of(
      tiers | std::views::pairwise, [](const auto& pair) -> bool {
        const auto& [previous, current] = pair;
        return current.IdleTime > previous.IdleTime &&
               current.ChunkSizeBytes >= previous.ChunkSizeBytes;
      });
  return {
      .Text =
          {
              .Json = json + "]",
              .Expect = ordered ? Verdict::kAccept : Verdict::kReject,
          },
      .Value = ordered ? std::optional{std::move(tiers)} : std::nullopt,
  };
}

/// Options built from the input's choices, with the verdict the parser must
/// reach and, when it must accept them, what it must read.
[[nodiscard]] auto Document(FuzzedDataProvider& fdp)
    -> std::pair<Piece, std::optional<Options>> {
  constexpr int kArrayOdds = 32;
  if (fdp.ConsumeIntegralInRange(0, kArrayOdds - 1) == 0) {
    return {
        {
            .Json = R"([{"group": "g", "order": "o"}])",
            .Expect = Verdict::kReject,
        },
        std::nullopt,
    };
  }

  const auto group = Identifier(fdp);
  const auto order = Identifier(fdp);
  std::optional<Field<sqlextpp::Identifier>> counter;
  std::optional<Field<std::vector<Tier>>> tiers;
  std::optional<Field<std::uint64_t>> cache;
  std::vector<std::pair<std::string, Piece>> members;
  Verdict missing = Verdict::kAccept;
  for (const auto& [key, field] : {
           std::pair{std::string_view{"group"}, &group},
           std::pair{std::string_view{"order"}, &order},
       }) {
    if (fdp.ConsumeIntegralInRange(0, kRareOdds - 1) == 0) {
      missing = Verdict::kReject;
    } else {
      members.emplace_back(Key(fdp, key), field->Text);
    }
  }

  if (fdp.ConsumeBool()) {
    counter = Identifier(fdp);
    members.emplace_back(Key(fdp, "counter"), counter->Text);
  }

  if (fdp.ConsumeBool()) {
    tiers = Tiers(fdp);
    members.emplace_back(Key(fdp, "tiers"), tiers->Text);
  }

  if (fdp.ConsumeBool()) {
    cache = Integer(fdp, 0, kMaxU64, 0);
    members.emplace_back(Key(fdp, "cache_size_bytes"), cache->Text);
  }

  Piece document = Object(fdp, std::move(members));
  document.Json = std::format("{}{}{}", Space(fdp), document.Json, Space(fdp));
  document.Expect = Worse(document.Expect, missing);
  if (document.Expect != Verdict::kAccept || !group.Value || !order.Value) {
    return {std::move(document), std::nullopt};
  }

  return {
      std::move(document),
      Options{
          .Group = group.Value.value(),
          .Order = order.Value.value(),
          .Counter = counter.and_then(&Field<sqlextpp::Identifier>::Value)
                         .value_or(sqlextpp::Identifier{
                             std::string{Options::kDefaultCounter}}),
          .Tiers = tiers.and_then(&Field<std::vector<Tier>>::Value)
                       .value_or(std::ranges::to<std::vector>(
                           Options::kDefaultTiers)),
          .CacheSizeBytes = static_cast<std::size_t>(
              cache.and_then(&Field<std::uint64_t>::Value)
                  .value_or(Options::kDefaultCacheSizeBytes)),
      },
  };
}

[[nodiscard]] auto Parse(std::string_view json)
    -> std::pair<std::optional<Options>, std::string> {
  try {
    return {Options::FromJson(json), ""};
  } catch (const sqlextpp::exception::InvalidFunctionArgument& err) {
    return {std::nullopt, err.what()};
  }
}

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  return 0;
}

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  const auto [document, expected] =
      fdp.ConsumeBool()
          ? std::pair{Piece{
                          .Json = fdp.ConsumeRemainingBytesAsString(),
                          .Expect = Verdict::kUnsure,
                      },
                      std::optional<Options>{}}
          : Document(fdp);
  const auto [parsed, error] = Parse(document.Json);
  switch (document.Expect) {
    case Verdict::kAccept:
      if (!parsed) {
        smolqlite::fuzz::Violation("the parser accepts valid options",
                                   std::format("{}\n{}", document.Json, error));
      }

      if (parsed != expected) {
        smolqlite::fuzz::Violation("options parse to the values they spell",
                                   document.Json);
      }
      break;
    case Verdict::kReject:
      if (parsed) {
        smolqlite::fuzz::Violation("the parser refuses invalid options",
                                   document.Json);
      }
      break;
    case Verdict::kUnsure:
      break;
  }

  if (!parsed) {
    return 0;
  }

  const std::string written = parsed->ToJson();
  if (Parse(written).first != *parsed) {
    smolqlite::fuzz::Violation("options survive a JSON round trip", written);
  }

  return 0;
}
