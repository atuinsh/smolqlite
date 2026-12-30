#include "fuzz/twin.hpp"

#include <fuzzer/FuzzedDataProvider.h>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "fuzz/connection.hpp"
#include "fuzz/memfs.hpp"
#include "fuzz/phrases.hpp"

namespace smolqlite::fuzz {

namespace {

constexpr const char* kPath = "twin.db";
constexpr const char* kCopyPath = "copy.db";
constexpr std::string_view kPlainTable = "plain";
constexpr std::string_view kRefusedRekey =
    "smolqlite: cannot change the group or order of a merged row";
constexpr std::string_view kRefusedOrder =
    "smolqlite: order values must be integers";
constexpr std::string_view kRefusedMarker =
    "smolqlite: cannot write x'' over a packed value";
/// Leaves out what a service pass creates or alters the first time it needs it.
constexpr std::string_view kLastingSchemaSql =
    "SELECT type, name, tbl_name, iif(name GLOB '_smolqlite_[0-9]_chunks', "
    "NULL, sql) FROM sqlite_schema WHERE name NOT GLOB "
    "'_smolqlite_*_loose*' AND name NOT GLOB '_smolqlite_*_dictionaries' "
    "AND name NOT GLOB '_smolqlite_*_sweep' "
    "AND name NOT GLOB '_smolqlite_*_newest_delete' "
    "AND name NOT GLOB '_smolqlite_*_reuse_insert' "
    "AND name NOT GLOB '_smolqlite_[0-9]_insert' "
    "AND name NOT GLOB '_smolqlite_[0-9]_move' ORDER BY 1, 2";
constexpr std::int64_t kOrders = 24;
constexpr std::int64_t kUniques = 5;
constexpr std::int64_t kMaxTimeoutMs =
    std::numeric_limits<std::uint16_t>::max();
/// An idle time no fuzz run lasts, so only `Twin::Elapse` can reach it.
constexpr std::int64_t kHourMs = 3'600'000;
/// Longer than the idle times of every tier together.
constexpr std::int64_t kDayMs = 24 * kHourMs;
constexpr std::string_view kSchemaSql =
    "SELECT type, name, tbl_name, sql FROM sqlite_schema ORDER BY 1, 2";

template <typename T, std::size_t N>
[[nodiscard]] auto Pick(FuzzedDataProvider& fdp, const std::array<T, N>& from)
    -> const T& {
  return from.at(fdp.ConsumeIntegralInRange<std::size_t>(0, N - 1));
}

[[nodiscard]] auto Quote(std::string_view name) -> std::string {
  std::string quoted = "\"";
  for (const char byte : name) {
    quoted += byte;
    if (byte == '"') {
      quoted += '"';
    }
  }

  return quoted + "\"";
}

[[nodiscard]] auto JsonString(std::string_view text) -> std::string {
  std::string json = "\"";
  for (const char byte : text) {
    if (byte == '"' || byte == '\\') {
      json += '\\';
    }

    json += byte;
  }

  return json + "\"";
}

[[nodiscard]] auto Join(std::span<const std::string> parts,
                        std::string_view separator) -> std::string {
  return parts | std::views::join_with(separator) |
         std::ranges::to<std::string>();
}

/// Text or blob bytes, compressible or not, sometimes past a chunk's size.
[[nodiscard]] auto Bytes(FuzzedDataProvider& fdp) -> std::string {
  constexpr std::array<std::size_t, 8> kLimits = {
      16, 16, 16, 600, 600, 9000, 9000, 70'000,
  };
  constexpr std::string_view kWords = "lorem ipsum dolor sit amet ";
  const std::size_t size = fdp.ConsumeIntegralInRange(0UZ, Pick(fdp, kLimits));
  std::mt19937_64 rng{fdp.ConsumeIntegral<std::uint64_t>()};
  std::string bytes(size, '\0');
  switch (fdp.ConsumeIntegralInRange(0, 4)) {
    case 4:
      return PhraseBytes(rng(), size);
    case 0:
      std::ranges::fill(bytes, static_cast<char>(rng()));
      break;
    case 1:
      std::ranges::generate(
          bytes, [&rng] -> char { return static_cast<char>(rng()); });
      break;
    case 2:
      std::ranges::generate(bytes, [&rng, kWords] -> char {
        return kWords.at(rng() % kWords.size());
      });
      break;
    default: {
      const std::string prefix = fdp.ConsumeBytesAsString(size);
      std::ranges::copy(prefix, bytes.begin());
      break;
    }
  }

  return bytes;
}

[[nodiscard]] auto GroupValue(FuzzedDataProvider& fdp) -> Value {
  const auto groups = std::to_array<Value>({
      std::int64_t{0},
      std::int64_t{1},
      std::int64_t{-1},
      Text{"a"},
      Text{"b"},
      Text{"A"},
      Text{""},
      Text{"\xc3\xa9"},
      Text{"a "},
      Real{1.0},
      Real{2.5},
      Blob{"\x01"},
      Text{"1"},
      std::monostate{},
      std::numeric_limits<std::int64_t>::min(),
      std::numeric_limits<std::int64_t>::max(),
      Real{-0.0},
      Real{std::numeric_limits<double>::quiet_NaN()},
      Text{"e\xcc\x81"},
      Text{std::string{"a\0b", 3}},
      Text{std::string(300, 'g')},
      Blob{"a"},
      Blob{""},
  });
  return Pick(fdp, groups);
}

/// Which order values a statement may write.
enum class Orders : std::uint8_t {
  kIntegers,
  /// Anything but NULL: sqlite gives a NULL rowid alias a random rowid once
  /// the largest is taken, which the two tables would pick differently.
  kNonNull,
  kAny,
};

/// The orders a statement may write once `converted`.
[[nodiscard]] auto OrdersFor(const Schema& schema, bool converted) -> Orders {
  if (converted || schema.Risk == Hazards::kNone) {
    return Orders::kIntegers;
  }

  return schema.Shape == Schema::Layout::kOrderIsRowid ? Orders::kNonNull
                                                       : Orders::kAny;
}

[[nodiscard]] auto OrderValue(FuzzedDataProvider& fdp, Orders orders) -> Value {
  constexpr int kUnusualOdds = 6;
  constexpr std::array kBoundaries = {
      std::numeric_limits<std::int64_t>::min(),
      std::numeric_limits<std::int64_t>::max(),
      std::numeric_limits<std::int64_t>::max() - 1,
      std::int64_t{-1},
  };
  if (fdp.ConsumeIntegralInRange(0, kUnusualOdds - 1) != 0) {
    return fdp.ConsumeIntegralInRange<std::int64_t>(0, kOrders - 1);
  }

  if (fdp.ConsumeBool()) {
    return Pick(fdp, kBoundaries);
  }

  if (orders == Orders::kIntegers) {
    return fdp.ConsumeIntegral<std::int64_t>();
  }

  const auto others = std::to_array<Value>({
      Real{2.5},
      Real{3.0},
      Text{"7"},
      Text{"x"},
  });
  if (orders == Orders::kAny && fdp.ConsumeIntegralInRange<std::size_t>(
                                    0, others.size()) == others.size()) {
    return std::monostate{};
  }

  return Pick(fdp, others);
}

/// `bytes` as host-order UTF-16 that doesn't start with a byte order mark.
///
/// sqlite strips a leading mark of either order when it binds UTF-16 text and
/// when it reads text over 4000 bytes from a rowid table, so the plain table
/// would lose the mark or swap every unit after it.
[[nodiscard]] auto Utf16(std::string bytes) -> std::string {
  constexpr auto kReplacement =
      std::bit_cast<std::array<char, sizeof(char16_t)>>(char16_t{0xfffd});
  bytes.resize(bytes.size() & ~std::size_t{1});
  if (bytes.starts_with("\xfe\xff") || bytes.starts_with("\xff\xfe")) {
    std::ranges::copy(kReplacement, bytes.begin());
  }

  return bytes;
}

/// A value to write to a body column.
[[nodiscard]] auto BodyValue(FuzzedDataProvider& fdp) -> Value {
  enum class Kind : std::uint8_t {
    kNull,
    kInteger,
    kReal,
    kText,
    kText16,
    kBlob,
  };
  constexpr std::array kKinds = {
      Kind::kNull, Kind::kInteger, Kind::kReal, Kind::kText, Kind::kText,
      Kind::kText, Kind::kText16,  Kind::kBlob, Kind::kBlob, Kind::kBlob,
  };
  constexpr std::int64_t kSmallest = -2;
  constexpr std::int64_t kLargestSmall = 9;
  constexpr std::array kReals = {
      0.0,
      -0.0,
      1.5,
      3.0,
      std::numeric_limits<double>::max(),
      std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity(),
      std::numeric_limits<double>::quiet_NaN(),
      std::numeric_limits<double>::denorm_min(),
  };

  switch (Pick(fdp, kKinds)) {
    case Kind::kNull:
      return std::monostate{};
    case Kind::kInteger:
      return fdp.ConsumeBool()
                 ? fdp.ConsumeIntegral<std::int64_t>()
                 : fdp.ConsumeIntegralInRange(kSmallest, kLargestSmall);
    case Kind::kReal:
      return Real{Pick(fdp, kReals)};
    case Kind::kText:
      return Text{Bytes(fdp)};
    case Kind::kText16:
      return Text16{Utf16(Bytes(fdp))};
    case Kind::kBlob:
      return Blob{Bytes(fdp)};
  }
}

/// Whether sqlite binds `value` as NULL, as it does a NaN.
[[nodiscard]] auto BindsNull(const Value& value) -> bool {
  const auto* const real = std::get_if<Real>(&value);
  return std::holds_alternative<std::monostate>(value) ||
         (real != nullptr && std::isnan(real->Value));
}

/// A value to insert into `body`, which is never NULL for a rowid alias.
[[nodiscard]] auto InsertedValue(FuzzedDataProvider& fdp,
                                 const BodyColumn& body) -> Value {
  Value value = BodyValue(fdp);
  if (!body.RowidAlias || !BindsNull(value)) {
    return value;
  }

  return fdp.ConsumeIntegral<std::int64_t>();
}

[[nodiscard]] auto Conflict(FuzzedDataProvider& fdp) -> std::string_view {
  constexpr std::array<std::string_view, 6> kConflicts = {
      "", "OR IGNORE ", "OR REPLACE ", "OR ABORT ", "OR FAIL ", "OR ROLLBACK ",
  };
  return Pick(fdp, kConflicts);
}

/// A conflict clause under which a statement that fails a STRICT type check
/// on a later row also undoes its earlier rows.
///
/// Under OR IGNORE, OR FAIL and OR ROLLBACK, sqlite 3.54.1 opens no statement
/// journal unless a trigger may abort, so inside a transaction the plain table
/// keeps those rows and the smolqlite table, whose triggers may abort, does
/// not.
[[nodiscard]] auto AtomicConflict(FuzzedDataProvider& fdp) -> std::string_view {
  constexpr std::array<std::string_view, 3> kConflicts = {
      "",
      "OR REPLACE ",
      "OR ABORT ",
  };
  return Pick(fdp, kConflicts);
}

[[nodiscard]] auto Above(const Value& order, std::int64_t step) -> Value {
  const auto* const integer = std::get_if<std::int64_t>(&order);
  if (integer == nullptr) {
    return order;
  }

  std::int64_t sum = 0;
  return __builtin_add_overflow(*integer, step, &sum) ? *integer : sum;
}

/// Whether both statements failed on a constraint, which sqlite may report in
/// any order once a generated column exists.
[[nodiscard]] auto BothViolate(const Outcome& smol, const Outcome& plain)
    -> bool {
  return smol.PrimaryCode() == SQLITE_CONSTRAINT &&
         plain.PrimaryCode() == SQLITE_CONSTRAINT;
}

/// Whether smolqlite refused a mistyped row that the plain table skipped.
[[nodiscard]] auto IsEarlyTypeCheck(const Outcome& smol, const Outcome& plain)
    -> bool {
  return smol.Code == SQLITE_CONSTRAINT_DATATYPE && plain.Ok() &&
         plain.Changes == 0;
}

[[nodiscard]] auto IsRefusal(const Outcome& outcome) -> bool {
  return outcome.Code == SQLITE_CONSTRAINT_TRIGGER &&
         (outcome.Message.contains(kRefusedRekey) ||
          outcome.Message.contains(kRefusedOrder) ||
          outcome.Message.contains(kRefusedMarker));
}

[[nodiscard]] auto Mismatch(std::span<const Row> smol,
                            std::span<const Row> plain) -> std::string {
  const auto [smol_row, plain_row] = std::ranges::mismatch(smol, plain);
  const auto index = std::distance(smol.begin(), smol_row);
  const auto row = [](std::span<const Row> rows,
                      std::span<const Row>::iterator first) -> std::string {
    return first == rows.end() ? "(none)" : Literal(std::span{first, 1});
  };

  return std::format(
      "{} smolqlite rows, {} plain rows, first difference at "
      "{}:\nsmolqlite: {}plain:     {}",
      smol.size(), plain.size(), index, row(smol, smol_row),
      row(plain, plain_row));
}

[[nodiscard]] auto ParamsLiteral(std::span<const Value> params) -> std::string {
  const Row row{params.begin(), params.end()};
  return Literal(std::span{&row, 1});
}

[[nodiscard]] auto SqlString(std::string_view text) -> std::string {
  std::string quoted = "'";
  for (const char byte : text) {
    quoted += byte;
    if (byte == '\'') {
      quoted += '\'';
    }
  }

  return quoted + "'";
}

[[nodiscard]] auto Pragma(std::string_view name, std::string_view value)
    -> std::string {
  return std::format("PRAGMA {} = {}", name, value);
}

/// Whether to add a hazard, a schema feature smolqlite may refuse, when `risk`
/// allows them.
[[nodiscard]] auto RollHazard(FuzzedDataProvider& fdp, Hazards risk) -> bool {
  constexpr int kOdds = 13;
  return risk == Hazards::kAllowed &&
         fdp.ConsumeIntegralInRange(0, kOdds - 1) == 0;
}

[[nodiscard]] auto ChooseGroupType(FuzzedDataProvider& fdp, bool strict)
    -> std::string {
  constexpr std::array<std::string_view, 5> kStrict = {
      "INTEGER", "TEXT", "TEXT COLLATE NOCASE", "ANY", "BLOB",
  };
  constexpr std::array<std::string_view, 7> kLoose = {
      "", "INTEGER", "TEXT", "TEXT COLLATE NOCASE", "BLOB", "NUMERIC", "REAL",
  };
  return std::string{strict ? Pick(fdp, kStrict) : Pick(fdp, kLoose)};
}

/// Choose how `schema` declares its order column and keeps keys unique.
void ChooseKey(FuzzedDataProvider& fdp, Schema& schema) {
  constexpr std::array<std::string_view, 2> kStrict = {"INTEGER", "ANY"};
  constexpr std::array<std::string_view, 4> kLoose = {
      "INTEGER",
      "",
      "NUMERIC",
      "INT",
  };
  switch (schema.Shape) {
    case Schema::Layout::kOrderIsRowid:
      schema.OrderType = "INTEGER PRIMARY KEY";
      schema.KeyKind = Pick(fdp, std::array{
                                     Schema::Key::kConstraint,
                                     Schema::Key::kIndex,
                                     Schema::Key::kNone,
                                 });
      return;
    case Schema::Layout::kWithoutRowid:
      schema.Sequence = true;
      [[fallthrough]];
    case Schema::Layout::kRowid:
      schema.OrderType =
          std::string{schema.Strict ? Pick(fdp, kStrict) : Pick(fdp, kLoose)};
      if (schema.Shape == Schema::Layout::kRowid) {
        schema.KeyKind = RollHazard(fdp, schema.Risk)
                             ? Schema::Key::kNone
                             : Pick(fdp, std::array{
                                             Schema::Key::kConstraint,
                                             Schema::Key::kIndex,
                                         });
      }
      return;
  }
}

[[nodiscard]] auto BodyType(FuzzedDataProvider& fdp, const Schema& schema)
    -> std::string_view {
  constexpr std::array<std::string_view, 2> kStrict = {"BLOB", "ANY"};
  constexpr std::array<std::string_view, 7> kLoose = {
      "", "TEXT", "BLOB", "INTEGER", "REAL", "NUMERIC", "VARCHAR(10)",
  };
  if (!schema.Strict) {
    return Pick(fdp, kLoose);
  }

  return RollHazard(fdp, schema.Risk) ? "TEXT" : Pick(fdp, kStrict);
}

[[nodiscard]] auto ChooseBodies(FuzzedDataProvider& fdp, const Schema& schema)
    -> std::vector<BodyColumn> {
  constexpr std::array<std::string_view, 5> kNames = {
      "body", "Body Text", "say \"hi\"", "select", "\xc3\xbc",
  };
  constexpr std::array<std::string_view, 4> kCollations = {
      "",
      "",
      " COLLATE NOCASE",
      " COLLATE RTRIM",
  };
  constexpr int kNotNullOdds = 6;
  constexpr int kDefaultOdds = 4;
  const auto first =
      fdp.ConsumeIntegralInRange<std::size_t>(0, kNames.size() - 1);
  const auto count = fdp.ConsumeIntegralInRange(1, 2);
  std::vector<BodyColumn> bodies;
  for (const int index : std::views::iota(0, count)) {
    const std::string_view type = BodyType(fdp, schema);
    std::string declaration{type};
    declaration += Pick(fdp, kCollations);
    if (fdp.ConsumeIntegralInRange(0, kNotNullOdds - 1) == 0) {
      declaration += " NOT NULL";
    }

    if (fdp.ConsumeIntegralInRange(0, kDefaultOdds - 1) == 0) {
      declaration += " DEFAULT 'dflt'";
    }

    const std::string name{
        kNames.at((first + static_cast<std::size_t>(index)) % kNames.size())};
    bool rowid_alias = false;
    if (RollHazard(fdp, schema.Risk)) {
      constexpr std::string_view kPrimaryKey = " PRIMARY KEY";
      const auto hazards = std::to_array<std::string>({
          std::format(" CHECK({} IS NOT 7)", Quote(name)),
          " GENERATED ALWAYS AS ('g')",
          std::string{kPrimaryKey},
          " UNIQUE",
          " REFERENCES parent(x)",
      });
      const std::string& hazard = Pick(fdp, hazards);
      rowid_alias = hazard == kPrimaryKey && type == "INTEGER" &&
                    schema.Shape == Schema::Layout::kRowid;
      declaration += hazard;
    }

    bodies.push_back({
        .Name = name,
        .Declaration = std::move(declaration),
        .Merged = index == 0 || fdp.ConsumeBool(),
        .RowidAlias = rowid_alias,
    });
  }

  return bodies;
}

[[nodiscard]] auto ChooseClauses(FuzzedDataProvider& fdp, const Schema& schema)
    -> std::vector<std::string> {
  if (!RollHazard(fdp, schema.Risk)) {
    return {};
  }

  const std::string& name = schema.Bodies.front().Name;
  const std::string body = Quote(name);
  const auto clauses = std::to_array<std::string>({
      std::format("{} INTEGER GENERATED ALWAYS AS (length({}))",
                  Quote(name + "_len"), body),
      std::format("CHECK(length({}) >= 0)", body),
      std::format("UNIQUE({})", body),
      std::format("{} BLOB", Quote(name + "_inline")),
  });
  return {Pick(fdp, clauses)};
}

[[nodiscard]] auto ChooseObjects(FuzzedDataProvider& fdp, Hazards risk)
    -> std::vector<std::string> {
  constexpr std::array<std::string_view, 5> kHazards = {
      "CREATE INDEX {name:hazard} ON {bare}({w})",
      "CREATE VIEW {name:hazard} AS SELECT {w} FROM {bare}",
      "CREATE TRIGGER {name:hazard} AFTER INSERT ON {bare} BEGIN SELECT "
      "NEW.{w}; END",
      "CREATE INDEX {name:hazard} ON {bare}(length({w}))",
      "CREATE UNIQUE INDEX {name:hazard} ON {bare}({g}, {o}) WHERE {o} > 0",
  };
  std::vector<std::string> objects = {
      "CREATE TABLE IF NOT EXISTS parent(x PRIMARY KEY)",
      "WITH RECURSIVE n(i) AS (SELECT -2 UNION ALL SELECT i + 1 FROM n WHERE "
      "i < 9) INSERT OR IGNORE INTO parent(x) SELECT i FROM n UNION ALL "
      "SELECT CAST(i AS TEXT) FROM n UNION ALL SELECT 'dflt'",
  };
  if (fdp.ConsumeBool()) {
    objects.emplace_back(
        "CREATE VIEW {name:view} AS SELECT {g}, {o} FROM {bare}");
  }

  if (fdp.ConsumeBool()) {
    objects.emplace_back(
        "CREATE TRIGGER {name:trigger} AFTER INSERT ON {bare} BEGIN SELECT "
        "1; END");
  }

  if (fdp.ConsumeBool()) {
    objects.emplace_back("CREATE INDEX {name:order} ON {bare}({o}, {g})");
  }

  if (RollHazard(fdp, risk)) {
    objects.emplace_back(Pick(fdp, kHazards));
  }

  return objects;
}

/// The `tiers` of a `smolqlite_column` options object, as JSON.
[[nodiscard]] auto ChooseTiers(FuzzedDataProvider& fdp, Hazards risk)
    -> std::string {
  constexpr std::array<std::uint64_t, 3> kFirstIdleMs = {0, 0, kHourMs};
  constexpr std::array<std::uint64_t, 3> kIdleStepsMs = {1, 1000, kHourMs};
  constexpr std::array<std::uint64_t, 5> kChunkBytes = {
      4096, 4096, 6000, 16'384, 65'536,
  };
  constexpr std::uint64_t kUndersizedChunkBytes = 1000;
  constexpr int kMaxTiers = 3;
  constexpr int kTooManyTiers = 9;
  constexpr int kSlowLevelOdds = 16;
  constexpr int kMaxFastLevel = 9;
  constexpr int kMaxLevel = 22;
  if (RollHazard(fdp, risk)) {
    return "[]";
  }

  const auto count = RollHazard(fdp, risk)
                         ? kTooManyTiers
                         : fdp.ConsumeIntegralInRange(1, kMaxTiers);
  std::uint64_t idle_ms = 0;
  std::uint64_t chunk_bytes = 0;
  std::vector<std::string> tiers;
  for (const int tier : std::views::iota(0, count)) {
    const std::uint64_t step =
        tier == 0 ? Pick(fdp, kFirstIdleMs) : Pick(fdp, kIdleStepsMs);
    idle_ms += tier > 0 && RollHazard(fdp, risk) ? 0 : step;

    chunk_bytes = std::max(chunk_bytes, Pick(fdp, kChunkBytes));
    const int level = fdp.ConsumeIntegralInRange(
        1, fdp.ConsumeIntegralInRange(0, kSlowLevelOdds - 1) == 0
               ? kMaxLevel
               : kMaxFastLevel);
    const std::uint64_t tier_bytes =
        RollHazard(fdp, risk) ? kUndersizedChunkBytes : chunk_bytes;
    const int tier_level = RollHazard(fdp, risk) ? 0 : level;
    const std::string_view extra =
        RollHazard(fdp, risk) ? R"(, "extra": 1)" : "";
    tiers.push_back(std::format(
        R"({{"idle_time_ms": {}, "chunk_size_bytes": {}, "level": {}{}}})",
        idle_ms, tier_bytes, tier_level, extra));
  }

  return std::format("[{}]", Join(tiers, ", "));
}

/// Statements that change how sqlite runs smolqlite's SQL but not what either
/// table holds.
[[nodiscard]] auto ChoosePragmas(FuzzedDataProvider& fdp)
    -> std::vector<std::string> {
  constexpr std::array<std::string_view, 8> kPragmas = {
      "PRAGMA trusted_schema = OFF",
      "PRAGMA case_sensitive_like = ON",
      "PRAGMA reverse_unordered_selects = ON",
      "PRAGMA automatic_index = OFF",
      "PRAGMA temp_store = MEMORY",
      "PRAGMA secure_delete = ON",
      "PRAGMA legacy_alter_table = ON",
      "PRAGMA cache_spill = OFF",
  };
  constexpr int kOdds = 4;
  std::vector<std::string> pragmas;
  for (const std::string_view pragma : kPragmas) {
    if (fdp.ConsumeIntegralInRange(0, kOdds - 1) == 0) {
      pragmas.emplace_back(pragma);
    }
  }

  return pragmas;
}

/// `SQLITE_DBCONFIG_*` options that make sqlite stricter with smolqlite's SQL,
/// each with the value to give it.
[[nodiscard]] auto ChooseDbConfigs(FuzzedDataProvider& fdp)
    -> std::vector<std::pair<int, bool>> {
  constexpr std::array kConfigs = {
      std::pair{SQLITE_DBCONFIG_DEFENSIVE, true},
      std::pair{SQLITE_DBCONFIG_DQS_DDL, false},
      std::pair{SQLITE_DBCONFIG_DQS_DML, false},
  };
  constexpr int kOdds = 4;
  std::vector<std::pair<int, bool>> configs;
  for (const auto& config : kConfigs) {
    if (fdp.ConsumeIntegralInRange(0, kOdds - 1) == 0) {
      configs.push_back(config);
    }
  }

  return configs;
}

/// Delete the copy `Twin::Copy` made, and its journals, if any.
void RemoveCopy() {
  sqlite3_vfs* const vfs = sqlite3_vfs_find(Memfs::kName);
  for (const std::string_view suffix : {"", "-journal", "-wal", "-shm"}) {
    const std::string path = std::format("{}{}", kCopyPath, suffix);
    static_cast<void>(vfs->xDelete(vfs, path.c_str(), 0));
  }
}

/// A `cache_size_bytes` small enough that reads evict chunks, if any.
[[nodiscard]] auto ChooseCacheSize(FuzzedDataProvider& fdp)
    -> std::optional<std::uint64_t> {
  constexpr std::array<std::optional<std::uint64_t>, 5> kSizes = {
      std::nullopt, std::nullopt, 0, 4096, 65'536,
  };
  return Pick(fdp, kSizes);
}

struct Damage {
  std::string Sql;
  std::vector<Value> Params;
  bool Detectable;
};

[[nodiscard]] auto ChooseDamage(FuzzedDataProvider& fdp,
                                std::string_view chunks, const Row& victim,
                                std::int64_t config) -> Damage {
  enum class Kind : std::uint8_t {
    kFlip,
    kTruncate,
    kReplace,
    kMove,
    kDelete,
    kOptions,
  };
  constexpr std::array kKinds = {
      Kind::kFlip, Kind::kFlip,   Kind::kTruncate, Kind::kReplace,
      Kind::kMove, Kind::kDelete, Kind::kOptions,
  };
  constexpr std::size_t kMaxReplacementBytes = 64;
  constexpr int kLastBit = std::numeric_limits<unsigned char>::digits - 1;
  const Value& chunk = victim.at(0);
  std::string data = std::get<Blob>(victim.at(1)).Bytes;
  const std::string rewrite =
      std::format("UPDATE {} SET data = ?1 WHERE id = ?2", chunks);
  // Chunk data carries a checksum, so a read of a row in a chunk whose data
  // changed fails or returns the row as it was. Nothing checks where a chunk
  // says it sits, so moving or deleting one may change what a read returns.
  switch (Pick(fdp, kKinds)) {
    case Kind::kFlip:
      if (!data.empty()) {
        auto& byte = data.at(
            fdp.ConsumeIntegralInRange<std::size_t>(0, data.size() - 1));
        byte = std::to_integer<char>(
            std::bit_cast<std::byte>(byte) ^
            (std::byte{1} << fdp.ConsumeIntegralInRange(0, kLastBit)));
      }

      return {
          .Sql = rewrite,
          .Params = {Blob{data}, chunk},
          .Detectable = true,
      };
    case Kind::kTruncate:
      data.resize(fdp.ConsumeIntegralInRange<std::size_t>(0, data.size()));
      return {
          .Sql = rewrite,
          .Params = {Blob{data}, chunk},
          .Detectable = true,
      };
    case Kind::kReplace: {
      const std::string replacement = fdp.ConsumeBytesAsString(
          fdp.ConsumeIntegralInRange(0UZ, kMaxReplacementBytes));
      return {
          .Sql = rewrite,
          .Params = {Blob{replacement}, chunk},
          .Detectable = true,
      };
    }
    case Kind::kMove:
      return {
          .Sql = std::format("UPDATE {} SET grp = ?1, first_ord = ?2, "
                             "last_ord = ?3 WHERE id = ?4",
                             chunks),
          .Params =
              {
                  GroupValue(fdp),
                  OrderValue(fdp, Orders::kIntegers),
                  OrderValue(fdp, Orders::kIntegers),
                  chunk,
              },
          .Detectable = false,
      };
    case Kind::kDelete:
      return {
          .Sql = std::format("DELETE FROM {} WHERE id = ?1", chunks),
          .Params = {chunk},
          .Detectable = false,
      };
    case Kind::kOptions:
      return {
          .Sql = "UPDATE main._smolqlite_config SET options = ?1 WHERE id = ?2",
          .Params =
              {
                  Text{fdp.ConsumeRandomLengthString(kMaxReplacementBytes)},
                  config,
              },
          .Detectable = false,
      };
  }

  std::unreachable();
}

}  // namespace

struct Twin::Names {
  std::string Table;
  std::string Quoted;
  /// The table's name when the twin created it, which object names keep.
  std::string Prefix;
  std::vector<std::string> Write;
  std::vector<std::string> Read;
  std::string Log;
};

struct Twin::Statement {
  std::string Sql;
  std::vector<Value> Params;
  std::size_t Body = 0;
  std::optional<std::pair<Value, Value>> Key;
  bool Sorted = false;
};

auto Schema::Generate(FuzzedDataProvider& fdp, Hazards risk, Journal journal)
    -> Schema {
  constexpr std::array<std::string_view, 4> kTables = {
      "t",
      "T T",
      "say \"t\"",
      "order",
  };
  constexpr std::array<std::string_view, 2> kGroupNames = {"grp", "Group"};
  constexpr std::array<std::string_view, 2> kOrderNames = {"ord", "o r d"};
  constexpr std::array<std::string_view, 3> kEncodings = {
      "'UTF-8'",
      "'UTF-16le'",
      "'UTF-16be'",
  };
  constexpr std::array kPageSizes = {512, 1024, 4096, 65536};
  constexpr std::array<std::string_view, 3> kAutoVacuums = {
      "NONE",
      "FULL",
      "INCREMENTAL",
  };
  constexpr std::array<std::string_view, 5> kJournalModes = {
      "DELETE", "TRUNCATE", "PERSIST", "WAL", "MEMORY",
  };
  constexpr std::array kCacheSizes = {-2000, 3};

  Schema schema{
      .Risk = risk,
      .Table = std::string{Pick(fdp, kTables)},
      .Shape = Pick(fdp,
                    std::array{
                        Layout::kRowid,
                        Layout::kOrderIsRowid,
                        Layout::kWithoutRowid,
                    }),
      .Strict = fdp.ConsumeBool(),
      .Group = std::string{Pick(fdp, kGroupNames)},
      .GroupType = {},
      .GroupNotNull = !RollHazard(fdp, risk),
      .Order = std::string{Pick(fdp, kOrderNames)},
      .OrderType = {},
      .OrderNotNull = !RollHazard(fdp, risk),
      .Sequence = fdp.ConsumeBool(),
      .Unique = fdp.ConsumeBool(),
      .KeyKind = Key::kConstraint,
      .Bodies = {},
      .Clauses = {},
      .Objects = {},
      .Tiers = {},
      .Counter = std::nullopt,
      .CacheSizeBytes = std::nullopt,
      .Misnaming = Misnamed::kNone,
      .Encoding = std::string{Pick(fdp, kEncodings)},
      .PageSize = Pick(fdp, kPageSizes),
      .AutoVacuum = std::string{Pick(fdp, kAutoVacuums)},
      .JournalMode = std::string{Pick(fdp, kJournalModes)},
      .CacheSize = Pick(fdp, kCacheSizes),
      .RecursiveTriggers = fdp.ConsumeBool(),
      .BodyIndex = fdp.ConsumeBool(),
      .Audit = fdp.ConsumeBool(),
      .Pragmas = {},
      .DbConfigs = {},
      .Dictionary = false,
      .Decoys = Pick(fdp,
                     std::array{
                         Decoy::kNone,
                         Decoy::kNone,
                         Decoy::kNone,
                         Decoy::kTemp,
                     }),
  };

  if (journal == Journal::kDurable && schema.JournalMode == "MEMORY") {
    schema.JournalMode = "DELETE";
  }

  schema.GroupType = ChooseGroupType(fdp, schema.Strict);
  ChooseKey(fdp, schema);
  if (schema.Sequence) {
    schema.Counter = "seq";
  }

  if (schema.Shape == Layout::kWithoutRowid && RollHazard(fdp, risk)) {
    schema.Counter.reset();
  }

  if (RollHazard(fdp, risk)) {
    schema.Counter = fdp.ConsumeBool() ? "nope" : "u";
  }

  if (RollHazard(fdp, risk)) {
    schema.Misnaming = Pick(fdp, std::array{
                                     Misnamed::kGroupIsOrder,
                                     Misnamed::kGroupIsBody,
                                     Misnamed::kNoGroup,
                                     Misnamed::kNoTable,
                                     Misnamed::kCounterIsBody,
                                 });
  }

  schema.Bodies = ChooseBodies(fdp, schema);
  schema.Clauses = ChooseClauses(fdp, schema);
  schema.Objects = ChooseObjects(fdp, risk);
  schema.Tiers = ChooseTiers(fdp, risk);
  schema.CacheSizeBytes = ChooseCacheSize(fdp);
  schema.Dictionary = fdp.ConsumeIntegralInRange(0, 3) == 0;
  schema.Pragmas = ChoosePragmas(fdp);
  schema.DbConfigs = ChooseDbConfigs(fdp);
  return schema;
}

Twin::Twin(FuzzedDataProvider& fdp, Schema schema, Options options)
    : fdp_(fdp),
      schema_(std::move(schema)),
      options_(std::move(options)),
      inline_(schema_.Bodies.size(), false),
      inline_names_(
          schema_.Bodies |
          std::views::transform([](const BodyColumn& body) -> std::string {
            return body.Name + "_inline";
          }) |
          std::ranges::to<std::vector>()),
      config_ids_(schema_.Bodies.size()),
      smol_prefix_(schema_.Table),
      plain_table_(kPlainTable),
      encoding_(schema_.Encoding.contains("16") ? TextEncoding::kUtf16
                                                : TextEncoding::kUtf8) {}

auto Twin::Connect() const -> std::unique_ptr<Connection> {
  auto db = Open(kPath);
  if (db == nullptr) {
    Violation("the twin's database opens", "");
  }

  return db;
}

auto Twin::Open(const char* path) const -> std::unique_ptr<Connection> {
  auto opened = Connection::TryOpen(path, Memfs::kName);
  if (!opened) {
    if (options_.Tolerated(opened.error())) {
      return nullptr;
    }

    Violation("a connection opens", opened.error().Message);
  }

  auto db = *std::move(opened);
  std::vector<std::string> pragmas = {
      Pragma("encoding", schema_.Encoding),
      Pragma("journal_mode", schema_.JournalMode),
      Pragma("synchronous", "FULL"),
      Pragma("cell_size_check", "ON"),
      Pragma("foreign_keys", "ON"),
      Pragma("cache_size", std::format("{}", schema_.CacheSize)),
      Pragma("recursive_triggers", schema_.RecursiveTriggers ? "ON" : "OFF"),
  };
  pragmas.append_range(schema_.Pragmas);
  for (const std::string& pragma : pragmas) {
    if (const Outcome outcome = db->Run(pragma); !outcome.Ok()) {
      if (options_.Tolerated(outcome)) {
        return nullptr;
      }

      Violation("a connection takes its settings",
                std::format("{}\n{}", pragma, outcome.Message));
    }
  }

  for (const auto& [option, enabled] : schema_.DbConfigs) {
    db->Configure(option, enabled);
  }

  const auto decoys = std::string_view{path} == kPath
                          ? DecoyStatements()
                          : std::vector<std::string>{};
  for (const std::string& statement : decoys) {
    if (const Outcome outcome = db->Run(statement); !outcome.Ok()) {
      if (options_.Tolerated(outcome)) {
        return nullptr;
      }

      Violation("a connection sees its decoys",
                std::format("{}\n{}", statement, outcome.Message));
    }
  }

  return db;
}

auto Twin::DecoyStatements() const -> std::vector<std::string> {
  constexpr std::int64_t kDecoyConfigs = 2;
  switch (schema_.Decoys) {
    case Schema::Decoy::kNone:
      return {};
    case Schema::Decoy::kTemp:
      break;
  }

  std::vector<std::string> statements = {
      "CREATE TEMP TABLE _smolqlite_config(id INTEGER PRIMARY KEY, tbl, col, "
      "options, format)",
  };
  for (const std::int64_t config : std::views::iota(1, kDecoyConfigs + 1)) {
    const std::string prefix = std::format("temp._smolqlite_{}", config);
    statements.push_back(std::format(
        "INSERT INTO temp._smolqlite_config VALUES ({}, {}, {}, 'decoy', 1)",
        config, SqlString(schema_.Table),
        SqlString(schema_.Bodies.front().Name)));
    statements.push_back(std::format(
        "CREATE TABLE {}_chunks(id INTEGER PRIMARY KEY, grp, first_ord, "
        "last_ord, tier, idle_since_ms, data)",
        prefix));
    statements.push_back(
        std::format("INSERT INTO {}_chunks SELECT NULL, value, {}, {}, 0, 0, "
                    "x'0100' FROM json_each('[0, 1, -1, \"a\", \"b\", \"\"]')",
                    prefix, std::numeric_limits<std::int64_t>::min(),
                    std::numeric_limits<std::int64_t>::max()));
    statements.push_back(std::format("CREATE TABLE {}_dead(grp, ord)", prefix));
    statements.push_back(std::format(
        "INSERT INTO {}_dead SELECT value, 1 FROM json_each('[0, \"a\"]')",
        prefix));
    statements.push_back(
        std::format("CREATE TABLE {}_checkpoints(time_ms, counter)", prefix));
  }

  return statements;
}

auto Twin::Smol() const -> Names {
  return {
      .Table = schema_.Table,
      .Quoted = Quote(schema_.Table),
      .Prefix = smol_prefix_,
      .Write = std::views::enumerate(schema_.Bodies) |
               std::views::transform([this](const auto& pair) -> std::string {
                 const auto& [index, body] = pair;
                 const auto body_index = static_cast<std::size_t>(index);
                 return Quote(inline_.at(body_index)
                                  ? inline_names_.at(body_index)
                                  : body.Name);
               }) |
               std::ranges::to<std::vector>(),
      .Read = schema_.Bodies |
              std::views::transform([](const BodyColumn& body) -> std::string {
                return Quote(body.Name);
              }) |
              std::ranges::to<std::vector>(),
      .Log = Quote(smol_prefix_ + "_log"),
  };
}

auto Twin::Plain() const -> Names {
  const auto columns =
      schema_.Bodies |
      std::views::transform([](const BodyColumn& body) -> std::string {
        return Quote(body.Name);
      }) |
      std::ranges::to<std::vector>();
  return {
      .Table = plain_table_,
      .Quoted = Quote(plain_table_),
      .Prefix = std::string{kPlainTable},
      .Write = columns,
      .Read = columns,
      .Log = Quote(std::format("{}_log", kPlainTable)),
  };
}

auto Twin::Render(std::string_view sql, const Names& names,
                  std::size_t body) const -> std::string {
  constexpr std::string_view kNamePrefix = "name:";
  const auto token = [&](std::string_view name) -> std::string {
    if (name == "t") {
      return "main." + names.Quoted;
    }
    if (name == "bare") {
      return names.Quoted;
    }
    if (name == "g") {
      return Quote(schema_.Group);
    }
    if (name == "o") {
      return Quote(schema_.Order);
    }
    if (name == "w") {
      return names.Write.at(body);
    }
    if (name == "r") {
      return names.Read.at(body);
    }
    if (name == "W") {
      return Join(names.Write, ", ");
    }
    if (name == "R") {
      return Join(names.Read, ", ");
    }
    if (name == "log") {
      return names.Log;
    }
    if (name.starts_with(kNamePrefix)) {
      return Quote(
          std::format("{}_{}", names.Prefix, name.substr(kNamePrefix.size())));
    }

    Violation("the harness names a known token", name);
  };

  std::string rendered;
  std::size_t cursor = 0;
  while (cursor < sql.size()) {
    const std::size_t open = sql.find('{', cursor);
    if (open == std::string_view::npos) {
      rendered += sql.substr(cursor);
      break;
    }

    const std::size_t close = sql.find('}', open);
    rendered += sql.substr(cursor, open - cursor);
    rendered += token(sql.substr(open + 1, close - open - 1));
    cursor = close + 1;
  }

  return rendered;
}

auto Twin::Columns() const -> std::string {
  std::string columns = schema_.Shape == Schema::Layout::kWithoutRowid
                            ? "{g}, {o}"
                            : "rowid, {g}, {o}";
  if (schema_.Sequence) {
    columns += ", seq";
  }

  if (schema_.Unique) {
    columns += ", u";
  }

  columns += ", {R}";
  for (const std::string& column : extra_columns_) {
    columns += ", " + Quote(column);
  }

  return columns;
}

auto Twin::KeyOf(const Row& row) const -> Row {
  const auto columns = schema_.Shape == Schema::Layout::kWithoutRowid ? 2 : 1;
  return row | std::views::take(columns) | std::ranges::to<std::vector>();
}

auto Twin::Ordering() const -> std::string_view {
  return schema_.Shape == Schema::Layout::kWithoutRowid ? "{g}, {o}"
                                                        : "{g}, {o}, rowid";
}

auto Twin::Run(const Connection& db, std::string_view sql,
               std::span<const Value> params) const -> Outcome {
  return db.Run(sql, params, encoding_);
}

auto Twin::Expect(const Connection& db, std::string_view sql) const -> bool {
  const Outcome outcome = db.Run(sql);
  if (outcome.Ok()) {
    return true;
  }

  if (options_.Tolerated(outcome)) {
    return false;
  }

  Violation("a harness statement succeeds",
            std::format("{}\n{}", sql, outcome.Message));
}

auto Twin::Meta(const Connection& db, std::string_view sql,
                std::span<const Value> params) const
    -> std::optional<std::vector<Row>> {
  Outcome outcome = db.Run(sql, params);
  if (outcome.Ok()) {
    return std::move(outcome.Rows);
  }

  if (options_.Tolerated(outcome)) {
    return std::nullopt;
  }

  Violation("a harness query succeeds",
            std::format("{}\n{}", sql, outcome.Message));
}

auto Twin::Dump(const Connection& db, const Names& names) const
    -> std::optional<std::vector<Row>> {
  const std::string sql = Render(
      std::format("SELECT {} FROM {{t}} ORDER BY {}", Columns(), Ordering()),
      names, 0);
  Outcome table = Run(db, sql);
  if (!table.Ok()) {
    if (options_.Tolerated(table)) {
      return std::nullopt;
    }

    Violation("a full read of a table succeeds",
              std::format("{}\n{}", sql, table.Message));
  }

  const Outcome log =
      Run(db, std::format("SELECT * FROM {} ORDER BY rowid", names.Log));
  if (!log.Ok() && options_.Tolerated(log)) {
    return std::nullopt;
  }

  if (log.Ok() && !log.Rows.empty()) {
    table.Rows.push_back({Text{"log"}});
    table.Rows.append_range(log.Rows);
  }

  return std::move(table.Rows);
}

auto Twin::Create(const Connection& db) -> bool {
  db.Exec(Pragma("encoding", schema_.Encoding));
  db.Exec(Pragma("page_size", std::format("{}", schema_.PageSize)));
  db.Exec(Pragma("auto_vacuum", schema_.AutoVacuum));

  std::vector<std::string> columns = {
      std::format("{} {}{}", Quote(schema_.Group), schema_.GroupType,
                  schema_.GroupNotNull ? " NOT NULL" : ""),
      std::format(
          "{} {}{}", Quote(schema_.Order), schema_.OrderType,
          schema_.OrderNotNull && schema_.Shape != Schema::Layout::kOrderIsRowid
              ? " NOT NULL"
              : ""),
  };
  if (schema_.Sequence) {
    columns.emplace_back("seq INTEGER NOT NULL");
  }

  if (schema_.Unique) {
    columns.emplace_back("u INTEGER UNIQUE");
  }

  for (const BodyColumn& body : schema_.Bodies) {
    columns.push_back(std::format("{} {}", Quote(body.Name), body.Declaration));
  }

  columns.append_range(schema_.Clauses);
  if (schema_.KeyKind == Schema::Key::kConstraint) {
    columns.emplace_back(schema_.Shape == Schema::Layout::kWithoutRowid
                             ? "PRIMARY KEY({g}, {o})"
                             : "UNIQUE({g}, {o})");
  }

  std::vector<std::string> options;
  if (schema_.Shape == Schema::Layout::kWithoutRowid) {
    options.emplace_back("WITHOUT ROWID");
  }

  if (schema_.Strict) {
    options.emplace_back("STRICT");
  }

  std::vector<std::string> statements = {
      std::format("CREATE TABLE {{bare}}({}) {}", Join(columns, ", "),
                  Join(options, ", ")),
  };
  if (schema_.KeyKind == Schema::Key::kIndex) {
    statements.emplace_back(
        "CREATE UNIQUE INDEX {name:key} ON {bare}({g}, {o})");
  }

  statements.append_range(schema_.Objects);
  for (const Names& names : {Plain(), Smol()}) {
    for (const std::string& statement : statements) {
      const std::string sql = Render(statement, names, 0);
      if (const Outcome outcome = db.Run(sql); !outcome.Ok()) {
        if (schema_.Risk == Hazards::kAllowed) {
          return false;
        }

        Violation("a generated schema is valid",
                  std::format("{}\n{}", sql, outcome.Message));
      }
    }
  }

  committed_ = Dump(db, Plain()).value_or(std::vector<Row>{});
  pending_ = committed_;
  return true;
}

auto Twin::Fill(const Connection& db, int rows) -> bool {
  return std::ranges::all_of(std::views::iota(0, rows), [&](int) -> bool {
    return Pair(db, NextInsert());
  });
}

auto Twin::Convert(const Connection& db) -> Conversion {
  enum class Wrap : std::uint8_t { kNone, kCommit, kRollback, kRollbackTo };
  constexpr std::array kWraps = {
      Wrap::kNone,     Wrap::kNone,       Wrap::kCommit,
      Wrap::kRollback, Wrap::kRollbackTo,
  };
  const Wrap wrap = Pick(fdp_, kWraps);
  auto start = Meta(db, kSchemaSql);
  if (!start) {
    return Conversion::kInterrupted;
  }

  convert_schema_ = *std::move(start);
  if ((wrap == Wrap::kRollback || wrap == Wrap::kRollbackTo) &&
      !ConvertAndRollBack(db, wrap == Wrap::kRollbackTo)) {
    return Conversion::kInterrupted;
  }

  if (wrap == Wrap::kCommit && !Expect(db, "BEGIN")) {
    return Conversion::kInterrupted;
  }

  const Conversion conversion = ConvertEach(db);
  if (conversion == Conversion::kInterrupted) {
    return conversion;
  }

  if (wrap == Wrap::kCommit && !db.IsAutocommit()) {
    const auto commit = Commit(db, "COMMIT");
    if (!commit) {
      return Conversion::kInterrupted;
    }

    if (!commit->Ok()) {
      Violation("a conversion commits", commit->Message);
    }
  }

  if (conversion == Conversion::kAccepted && !Check(db)) {
    return Conversion::kInterrupted;
  }

  return conversion;
}

auto Twin::ConvertAndRollBack(const Connection& db, bool savepoint) -> bool {
  const auto schema = Meta(db, kSchemaSql);
  const auto rows = Dump(db, Smol());
  const auto inline_columns = inline_;
  const auto config_ids = config_ids_;
  const bool begun =
      schema && rows && Expect(db, savepoint ? "SAVEPOINT convert" : "BEGIN");
  if (!begun || ConvertEach(db) == Conversion::kInterrupted ||
      !Expect(db, savepoint ? "ROLLBACK TO convert" : "ROLLBACK") ||
      (savepoint && !Expect(db, "RELEASE convert"))) {
    return false;
  }

  inline_ = inline_columns;
  config_ids_ = config_ids;
  converted_ = false;
  const auto schema_after = Meta(db, kSchemaSql);
  const auto rows_after = Dump(db, Smol());
  if (!schema_after || !rows_after) {
    return false;
  }

  if (*schema_after != *schema || *rows_after != *rows) {
    Violation("rolling back smolqlite_column restores the table",
              Mismatch(*rows_after, *rows));
  }

  return true;
}

auto Twin::ConvertEach(const Connection& db) -> Conversion {
  const std::string table = schema_.Misnaming == Schema::Misnamed::kNoTable
                                ? schema_.Table + "_missing"
                                : schema_.Table;
  for (const auto& [index, body] : std::views::enumerate(schema_.Bodies)) {
    if (!body.Merged || inline_.at(static_cast<std::size_t>(index))) {
      continue;
    }

    const auto schema = Meta(db, kSchemaSql);
    const auto rows = Dump(db, Smol());
    if (!schema || !rows) {
      return Conversion::kInterrupted;
    }

    const std::array<Value, 3> params = {
        Text{table},
        Text{body.Name},
        Text{OptionsJson(body.Name)},
    };
    const Outcome outcome = db.Run("SELECT smolqlite_column(?, ?, ?)", params);
    if (outcome.Ok() && schema_.Misnaming != Schema::Misnamed::kNone) {
      Violation("smolqlite_column refuses a call that misnames its columns",
                ParamsLiteral(params));
    }

    if (outcome.Ok()) {
      const auto body_index = static_cast<std::size_t>(index);
      inline_.at(body_index) = true;
      const std::array<Value, 2> key = {Text{schema_.Table}, Text{body.Name}};
      const auto config = Meta(
          db, "SELECT id FROM main._smolqlite_config WHERE tbl = ? AND col = ?",
          key);
      if (!config) {
        return Conversion::kInterrupted;
      }

      const auto config_id = std::get<std::int64_t>(config->at(0).at(0));
      config_ids_.at(body_index) = config_id;
      if (schema_.Dictionary && !PlantDictionary(db, config_id)) {
        return Conversion::kInterrupted;
      }

      continue;
    }

    if (options_.Tolerated(outcome)) {
      interrupted_ = Interruption{
          .Body = static_cast<std::size_t>(index),
          .Schemas = {*schema, convert_schema_},
      };
      return Conversion::kInterrupted;
    }

    return VerifyRefusal(db, outcome, *schema, *rows);
  }

  converted_ = true;
  return CreateLateObjects(db) ? Conversion::kAccepted
                               : Conversion::kInterrupted;
}

auto Twin::VerifyRefusal(const Connection& db, const Outcome& outcome,
                         const std::vector<Row>& schema,
                         const std::vector<Row>& rows) const -> Conversion {
  const auto schema_after = Meta(db, kSchemaSql);
  const auto rows_after = Dump(db, Smol());
  if (!schema_after || !rows_after) {
    return Conversion::kInterrupted;
  }

  if (*schema_after != schema || *rows_after != rows) {
    Violation("a refused smolqlite_column leaves the table as it was",
              outcome.Message);
  }

  if (schema_.Risk == Hazards::kNone) {
    Violation("smolqlite_column accepts a supported table",
              std::format("{} ({})", outcome.Message, outcome.Code));
  }

  return Conversion::kRefused;
}

auto Twin::OptionsJson(std::string_view body) const -> std::string {
  using enum Schema::Misnamed;
  const std::string group = [&] -> std::string {
    switch (schema_.Misnaming) {
      case kGroupIsOrder:
        return schema_.Order;
      case kGroupIsBody:
        return std::string{body};
      case kNoGroup:
        return schema_.Group + "_missing";
      case kNone:
      case kNoTable:
      case kCounterIsBody:
        return schema_.Group;
    }
  }();
  const auto counter = schema_.Misnaming == kCounterIsBody
                           ? std::optional{std::string{body}}
                           : schema_.Counter;
  return std::format(
      R"({{"group": {}, "order": {}, "tiers": {}{}{}}})", JsonString(group),
      JsonString(schema_.Order), schema_.Tiers,
      counter
          .transform([](const std::string& name) -> std::string {
            return std::format(R"(, "counter": {})", JsonString(name));
          })
          .value_or(""),
      schema_.CacheSizeBytes
          .transform([](std::uint64_t bytes) -> std::string {
            return std::format(R"(, "cache_size_bytes": {})", bytes);
          })
          .value_or(""));
}

auto Twin::CreateLateObjects(const Connection& db) -> bool {
  std::vector<std::string> statements;
  if (schema_.BodyIndex) {
    statements.emplace_back(
        "CREATE INDEX IF NOT EXISTS {name:body} ON {bare}({r})");
  }

  if (schema_.Audit) {
    statements.emplace_back(
        "CREATE TABLE IF NOT EXISTS {log}(op TEXT, grp, ord, body)");
    for (const auto& [event, row] : {
             std::pair{"INSERT", "NEW"},
             std::pair{"UPDATE", "NEW"},
             std::pair{"DELETE", "OLD"},
         }) {
      statements.push_back(std::format(
          "CREATE TRIGGER IF NOT EXISTS {{name:audit_{0}}} AFTER {0} ON "
          "{{bare}} "
          "BEGIN INSERT INTO {{log}}(op, grp, ord, body) VALUES ('{0}', "
          "{1}.{{g}}, {1}.{{o}}, {1}.{{r}}); END",
          event, row));
    }
  }

  if (statements.empty()) {
    return true;
  }

  const bool wrap = db.IsAutocommit();
  if (wrap && !Expect(db, "BEGIN")) {
    return false;
  }

  for (const Names& names : {Plain(), Smol()}) {
    for (const std::string& statement : statements) {
      if (!Expect(db, Render(statement, names, 0))) {
        return false;
      }
    }
  }

  if (!wrap) {
    return true;
  }

  const auto commit = Commit(db, "COMMIT");
  if (commit && !commit->Ok()) {
    Violation("creating the late objects commits", commit->Message);
  }

  return commit.has_value();
}

auto Twin::Commit(const Connection& db, std::string_view sql)
    -> std::optional<Outcome> {
  if (options_.TrackCommits) {
    auto plain = Dump(db, Plain());
    if (!plain) {
      return std::nullopt;
    }

    pending_ = *std::move(plain);
  }

  Outcome outcome = db.Run(sql);
  if (!outcome.Ok() && options_.Tolerated(outcome)) {
    return std::nullopt;
  }

  if (options_.TrackCommits && outcome.Ok()) {
    if (db.IsAutocommit()) {
      committed_ = pending_;
    }

    pending_ = committed_;
  }

  return outcome;
}

auto Twin::Pair(const Connection& db, const Statement& statement) -> bool {
  const bool wrap = options_.AtomicPairs && db.IsAutocommit();
  if (wrap && !Expect(db, "BEGIN")) {
    return false;
  }

  const bool in_transaction = !db.IsAutocommit();
  const std::string smol_sql = Render(statement.Sql, Smol(), statement.Body);
  const Outcome smol = Run(db, smol_sql, statement.Params);
  if (!smol.Ok() && options_.Tolerated(smol)) {
    return false;
  }

  const bool refused = !smol.Ok() && converted_ && IsRefusal(smol);
  const bool rolled_back = in_transaction && db.IsAutocommit();
  if (smol.Ok() || (!refused && !rolled_back)) {
    const Outcome plain = Run(
        db, Render(statement.Sql, Plain(), statement.Body), statement.Params);
    if (!plain.Ok() && options_.Tolerated(plain)) {
      return false;
    }

    Agree(smol, plain, statement, smol_sql);
  }

  if (wrap && !db.IsAutocommit()) {
    const auto commit = Commit(db, "COMMIT");
    if (!commit) {
      return false;
    }

    if (!commit->Ok()) {
      Violation("a write commits", commit->Message);
    }
  }

  if (db.IsAutocommit()) {
    savepoints_.clear();
  }

  if (!statement.Key) {
    return true;
  }

  const auto& [group, order] = *statement.Key;
  return Compare(db,
                 {
                     .Sql = std::format("SELECT {} FROM {{t}} WHERE {{g}} = ?1 "
                                        "AND {{o}} = ?2 ORDER BY {}",
                                        Columns(), Ordering()),
                     .Params = {group, order},
                     .Body = statement.Body,
                     .Key = std::nullopt,
                     .Sorted = false,
                 });
}

void Twin::Agree(const Outcome& smol, const Outcome& plain,
                 const Statement& statement, std::string_view sql) const {
  const auto describe = [&] -> std::string {
    return std::format(
        "{}\nparams:\n{}smolqlite: {} {} ({} changes)\nplain:     {} {} ({} "
        "changes)",
        sql, Literal(std::span{&statement.Params, 1}), smol.Code, smol.Message,
        smol.Changes, plain.Code, plain.Message, plain.Changes);
  };

  if ((smol.Code != plain.Code && !BothViolate(smol, plain) &&
       !IsEarlyTypeCheck(smol, plain)) ||
      smol.Changes != plain.Changes) {
    Violation("both tables accept or refuse a statement alike", describe());
  }

  auto smol_rows = smol.Rows;
  auto plain_rows = plain.Rows;
  if (statement.Sorted) {
    std::ranges::sort(smol_rows);
    std::ranges::sort(plain_rows);
  }

  if (smol_rows != plain_rows) {
    Violation(
        "both tables return the same rows",
        std::format("{}\n{}", describe(), Mismatch(smol_rows, plain_rows)));
  }
}

auto Twin::Compare(const Connection& db, const Statement& statement) const
    -> bool {
  const std::string smol_sql = Render(statement.Sql, Smol(), statement.Body);
  const Outcome smol = Run(db, smol_sql, statement.Params);
  const Outcome plain =
      Run(db, Render(statement.Sql, Plain(), statement.Body), statement.Params);
  if ((!smol.Ok() && options_.Tolerated(smol)) ||
      (!plain.Ok() && options_.Tolerated(plain))) {
    return false;
  }

  Agree(smol, plain, statement, smol_sql);
  return true;
}

auto Twin::NextInsert() -> Statement {
  const Orders orders = OrdersFor(schema_, converted_);
  std::string columns = "{g}, {o}";
  std::string values = "?, ?";
  if (schema_.Sequence) {
    columns += ", seq";
    values += ", ?";
  }

  if (schema_.Unique) {
    columns += ", u";
    values += ", ?";
  }

  // Every body that the twin writes goes through fuzz_replace_bom, because
  // sqlite reads large UTF-16 text that starts with a byte order mark back
  // differently from how it was written.
  columns += ", {W}";
  for (std::size_t body = 0; body < schema_.Bodies.size(); ++body) {
    values += ", fuzz_replace_bom(?)";
  }

  const int rows = fdp_.ConsumeIntegralInRange(0, 3) == 0
                       ? fdp_.ConsumeIntegralInRange(2, 4)
                       : 1;
  Statement statement;
  std::vector<std::string> tuples;
  for (int row = 0; row < rows; ++row) {
    const Value group = GroupValue(fdp_);
    const Value order = OrderValue(fdp_, orders);
    statement.Params.push_back(group);
    statement.Params.push_back(order);
    if (schema_.Sequence) {
      statement.Params.emplace_back(next_sequence_++);
    }

    if (schema_.Unique) {
      statement.Params.push_back(
          fdp_.ConsumeBool()
              ? Value{std::monostate{}}
              : Value{fdp_.ConsumeIntegralInRange<std::int64_t>(0, kUniques)});
    }

    for (const BodyColumn& body : schema_.Bodies) {
      statement.Params.push_back(InsertedValue(fdp_, body));
    }

    tuples.push_back(std::format("({})", values));
    statement.Key = {group, order};
  }

  if (rows > 1) {
    statement.Key.reset();
  }

  const std::string_view conflict =
      rows > 1 && schema_.Strict ? AtomicConflict(fdp_) : Conflict(fdp_);
  const std::string head = std::format("INSERT {}INTO {{t}}({}) VALUES {}",
                                       conflict, columns, Join(tuples, ", "));
  if (rows > 1 || fdp_.ConsumeIntegralInRange(0, 3) != 0) {
    statement.Sql = head;
    return statement;
  }

  statement.Sql = std::format(
      "INSERT INTO {{t}}({}) VALUES ({}) ON CONFLICT({{g}}, {{o}}) {}", columns,
      values,
      Pick(fdp_,
           std::array<std::string_view, 3>{
               "DO UPDATE SET {w} = excluded.{w}",
               "DO UPDATE SET {w} = fuzz_replace_bom(excluded.{w} || {r})",
               "DO NOTHING",
           }));
  statement.Body =
      fdp_.ConsumeIntegralInRange<std::size_t>(0, schema_.Bodies.size() - 1);
  return statement;
}

auto Twin::NextWrite() -> Statement {
  const Orders orders = OrdersFor(schema_, converted_);
  const auto body =
      fdp_.ConsumeIntegralInRange<std::size_t>(0, schema_.Bodies.size() - 1);
  const Value group = GroupValue(fdp_);
  const Value order = OrderValue(fdp_, orders);
  const Value last = Above(order, fdp_.ConsumeIntegralInRange(0, 4));
  const std::string_view returning =
      fdp_.ConsumeBool() ? "" : " RETURNING {g}, {o}, {r}";

  enum class Kind : std::uint8_t {
    kUpdate,
    kUpdateRange,
    kRekey,
    kShift,
    kSetUnique,
    kDelete,
    kDeleteRange,
    kDeleteWhere,
    kDeleteGroup,
    kInsertDefault,
    kInsert,
  };
  constexpr std::array kKinds = {
      Kind::kUpdate,      Kind::kUpdate,        Kind::kUpdateRange,
      Kind::kRekey,       Kind::kShift,         Kind::kSetUnique,
      Kind::kDelete,      Kind::kDeleteRange,   Kind::kDeleteWhere,
      Kind::kDeleteGroup, Kind::kInsertDefault, Kind::kInsert,
      Kind::kInsert,      Kind::kInsert,
  };

  switch (Pick(fdp_, kKinds)) {
    case Kind::kUpdate:
      return {
          .Sql = std::format("UPDATE {}{{t}} SET {{w}} = fuzz_replace_bom(?1) "
                             "WHERE {{g}} = ?2 AND {{o}} = ?3{}",
                             Conflict(fdp_), returning),
          .Params =
              {
                  BodyValue(fdp_),
                  group,
                  order,
              },
          .Body = body,
          .Key = std::pair{group, order},
          .Sorted = true,
      };
    case Kind::kUpdateRange: {
      const auto expressions = std::to_array<std::string>({
          "?1",
          "{r}",
          "{r} || ?1",
          "substr({r}, 2)",
          "CAST({r} AS BLOB)",
          "upper({r})",
          "NULL",
      });
      const std::string& expression = Pick(fdp_, expressions);
      return {
          .Sql = std::format("UPDATE {{t}} SET {{w}} = fuzz_replace_bom({}) "
                             "WHERE {{g}} = ?2 AND {{o}} BETWEEN ?3 AND ?4{}",
                             expression, returning),
          .Params =
              {
                  BodyValue(fdp_),
                  group,
                  order,
                  last,
              },
          .Body = body,
          .Key = std::nullopt,
          .Sorted = true,
      };
    }
    case Kind::kRekey: {
      constexpr std::array<std::string_view, 3> kConflicts = {
          "",
          "OR IGNORE ",
          "OR REPLACE ",
      };
      const Value new_group = fdp_.ConsumeBool() ? group : GroupValue(fdp_);
      const Value new_order = OrderValue(fdp_, orders);
      return {
          .Sql = std::format("UPDATE {}{{t}} SET {{g}} = ?1, {{o}} = ?2 "
                             "WHERE {{g}} = ?3 AND {{o}} = ?4",
                             Pick(fdp_, kConflicts)),
          .Params = {new_group, new_order, group, order},
          .Body = body,
          .Key = std::pair{new_group, new_order},
          .Sorted = false,
      };
    }
    case Kind::kShift: {
      using Limits = std::numeric_limits<std::int64_t>;
      // sqlite stores a sum that overflows as a REAL, an order smolqlite
      // refuses to merge, so a shift turns back at the ends of the range.
      auto delta = fdp_.ConsumeIntegralInRange<std::int64_t>(-2, 2);
      if (const auto* const start = std::get_if<std::int64_t>(&order);
          start != nullptr && (delta > 0 ? *start > Limits::max() - delta
                                         : *start < Limits::min() - delta)) {
        delta = -delta;
      }

      return {
          .Sql = "UPDATE {t} SET {o} = {o} + ?1 WHERE {g} = ?2 AND {o} = ?3",
          .Params = {delta, group, order},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    }
    case Kind::kSetUnique:
      if (!schema_.Unique) {
        return NextInsert();
      }

      return {
          .Sql = "UPDATE OR REPLACE {t} SET u = ?1 WHERE {g} = ?2 AND {o} = ?3",
          .Params =
              {
                  fdp_.ConsumeIntegralInRange<std::int64_t>(0, kUniques),
                  group,
                  order,
              },
          .Body = body,
          .Key = std::pair{group, order},
          .Sorted = false,
      };
    case Kind::kDelete:
      return {
          .Sql = std::format(
              "DELETE FROM {{t}} WHERE {{g}} = ?1 AND {{o}} = ?2{}", returning),
          .Params = {group, order},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = true,
      };
    case Kind::kDeleteRange:
      return {
          .Sql = std::format("DELETE FROM {{t}} WHERE {{g}} = ?1 AND {{o}} "
                             "BETWEEN ?2 AND ?3{}",
                             returning),
          .Params = {group, order, last},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = true,
      };
    case Kind::kDeleteWhere: {
      constexpr std::array<std::string_view, 4> kConditions = {
          "{r} = ?1",
          "{r} IS NULL",
          "length({r}) > ?1",
          "{g} = ?1 AND {r} < ?2",
      };
      return {
          .Sql = std::format("DELETE FROM {{t}} WHERE {}{}",
                             Pick(fdp_, kConditions), returning),
          .Params = {BodyValue(fdp_), group},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = true,
      };
    }
    case Kind::kDeleteGroup:
      return {
          .Sql = fdp_.ConsumeIntegralInRange(0, 3) == 0
                     ? "DELETE FROM {t}"
                     : "DELETE FROM {t} WHERE {g} = ?1",
          .Params = {group},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kInsertDefault: {
      if (std::ranges::any_of(schema_.Bodies, &BodyColumn::RowidAlias)) {
        return NextInsert();
      }

      const bool sequence = schema_.Sequence;
      Statement statement{
          .Sql = sequence ? "INSERT INTO {t}({g}, {o}, seq) VALUES (?1, ?2, ?3)"
                          : "INSERT INTO {t}({g}, {o}) VALUES (?1, ?2)",
          .Params = {group, order},
          .Body = body,
          .Key = std::pair{group, order},
      };
      if (sequence) {
        statement.Params.emplace_back(next_sequence_++);
      }

      return statement;
    }
    case Kind::kInsert:
      return NextInsert();
  }
}

auto Twin::NextRead() -> Statement {
  const auto body =
      fdp_.ConsumeIntegralInRange<std::size_t>(0, schema_.Bodies.size() - 1);
  enum class Kind : std::uint8_t {
    kEqual,
    kGreater,
    kAggregate,
    kNull,
    kGroup,
    kLike,
    kPoint,
  };
  constexpr std::array kKinds = {
      Kind::kEqual, Kind::kGreater, Kind::kAggregate, Kind::kNull,
      Kind::kGroup, Kind::kLike,    Kind::kPoint,
  };
  constexpr std::array<std::string_view, 4> kPatterns = {"a%", "%e%", "_", "%"};
  const std::string order{Ordering()};
  switch (Pick(fdp_, kKinds)) {
    case Kind::kEqual:
      return {
          .Sql = std::format("SELECT {{g}}, {{o}}, {{r}} FROM {{t}} WHERE "
                             "{{r}} = ?1 ORDER BY {}",
                             order),
          .Params = {BodyValue(fdp_)},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kGreater:
      return {
          .Sql = std::format("SELECT {{g}}, {{o}} FROM {{t}} WHERE {{r}} > "
                             "?1 ORDER BY {}",
                             order),
          .Params = {BodyValue(fdp_)},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kAggregate:
      return {
          .Sql =
              "SELECT count(*), total(length({r})), count(DISTINCT {r}) "
              "FROM {t}",
          .Params = {},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kNull:
      return {
          .Sql = std::format("SELECT {{g}}, {{o}}, typeof({{r}}) FROM {{t}} "
                             "WHERE {{r}} IS NULL ORDER BY {}",
                             order),
          .Params = {},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kGroup:
      return {
          .Sql = "SELECT {o}, {r} FROM {t} WHERE {g} = ?1 ORDER BY {r}, {o}",
          .Params = {GroupValue(fdp_)},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kLike:
      return {
          .Sql = std::format("SELECT {{g}}, {{o}}, length({{r}}), "
                             "hex(substr({{r}}, 1, 8)) FROM {{t}} WHERE "
                             "{{r}} LIKE ?1 ORDER BY {}",
                             order),
          .Params = {Text{std::string{Pick(fdp_, kPatterns)}}},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
    case Kind::kPoint:
      return {
          .Sql = std::format("SELECT {} FROM {{t}} WHERE {{g}} = ?1 AND "
                             "{{o}} = ?2 ORDER BY {}",
                             Columns(), order),
          .Params = {GroupValue(fdp_), OrderValue(fdp_, Orders::kIntegers)},
          .Body = body,
          .Key = std::nullopt,
          .Sorted = false,
      };
  }
}

auto Twin::Step(const Connection& db) -> bool {
  enum class Kind : std::uint8_t {
    kWrite,
    kRead,
    kService,
    kElapse,
    kControl,
    kMaintain,
    kMisuse,
    kAlter,
    kCopy,
  };
  constexpr std::array kKinds = {
      Kind::kWrite,    Kind::kWrite,   Kind::kWrite,   Kind::kWrite,
      Kind::kWrite,    Kind::kWrite,   Kind::kWrite,   Kind::kWrite,
      Kind::kWrite,    Kind::kWrite,   Kind::kWrite,   Kind::kWrite,
      Kind::kRead,     Kind::kRead,    Kind::kService, Kind::kService,
      Kind::kElapse,   Kind::kControl, Kind::kControl, Kind::kControl,
      Kind::kMaintain, Kind::kMisuse,  Kind::kAlter,   Kind::kCopy,
  };
  switch (Pick(fdp_, kKinds)) {
    case Kind::kWrite:
      return Write(db);
    case Kind::kRead:
      return Read(db);
    case Kind::kService:
      return Service(db);
    case Kind::kElapse:
      return Elapse(db);
    case Kind::kControl:
      return Control(db);
    case Kind::kMaintain:
      return Maintain(db);
    case Kind::kMisuse:
      return schema_.Risk == Hazards::kAllowed ? Misuse(db) : Read(db);
    case Kind::kAlter:
      return options_.Alters && db.IsAutocommit() ? Alter(db) : Read(db);
    case Kind::kCopy:
      return db.IsAutocommit() ? Copy(db) : Read(db);
  }
}

auto Twin::Write(const Connection& db) -> bool {
  return Pair(db, NextWrite());
}

auto Twin::Read(const Connection& db) -> bool {
  return Compare(db, NextRead());
}

auto Twin::Service(const Connection& db) -> bool {
  return ServiceFor(db, fdp_.ConsumeBool() ? 0 : kMaxTimeoutMs);
}

auto Twin::ServiceFor(const Connection& db, std::int64_t timeout_ms) const
    -> bool {
  const std::array<Value, 1> timeout = {timeout_ms};
  const Outcome outcome = db.Run("SELECT smolqlite_service(?)", timeout);
  if (!db.TriggersEnabled()) {
    Violation("smolqlite_service leaves triggers enabled", outcome.Message);
  }

  if (!outcome.Ok()) {
    if (options_.Tolerated(outcome)) {
      return false;
    }

    Violation("smolqlite_service succeeds",
              std::format("{} ({})", outcome.Message, outcome.Code));
  }

  return Check(db);
}

auto Twin::Elapse(const Connection& db) const -> bool {
  constexpr std::array<std::int64_t, 2> kElapsedMs = {kHourMs, kDayMs};
  return Elapse(db, Pick(fdp_, kElapsedMs));
}

auto Twin::Elapse(const Connection& db, std::int64_t elapsedMs) const -> bool {
  const auto configs = Meta(db, "SELECT id FROM main._smolqlite_config");
  if (!configs) {
    return false;
  }

  const std::array<Value, 1> elapsed = {elapsedMs};
  return std::ranges::all_of(*configs, [&](const Row& config) -> bool {
    const auto config_id = std::get<std::int64_t>(config.at(0));
    const std::array statements = {
        std::format(
            "UPDATE main._smolqlite_{}_checkpoints SET time_ms = time_ms - ?",
            config_id),
        std::format("UPDATE main._smolqlite_{}_chunks SET idle_since_ms = "
                    "idle_since_ms - ?",
                    config_id),
    };
    return std::ranges::all_of(statements, [&](const std::string& sql) -> bool {
      const Outcome outcome = db.Run(sql, elapsed);
      if (outcome.Ok()) {
        return true;
      }

      if (options_.Tolerated(outcome)) {
        return false;
      }

      Violation("a harness statement succeeds",
                std::format("{}\n{}", sql, outcome.Message));
    });
  });
}

auto Twin::Control(const Connection& db) -> bool {
  std::string sql;
  bool commits = false;
  if (db.IsAutocommit() || fdp_.ConsumeIntegralInRange(0, 4) == 0) {
    if (db.IsAutocommit() && fdp_.ConsumeBool()) {
      constexpr std::array<std::string_view, 3> kBegins = {
          "BEGIN",
          "BEGIN IMMEDIATE",
          "BEGIN EXCLUSIVE",
      };
      sql = Pick(fdp_, kBegins);
    } else {
      savepoints_.push_back(std::format("s{}", next_savepoint_++));
      sql = std::format("SAVEPOINT {}", savepoints_.back());
    }
  } else if (savepoints_.empty() || fdp_.ConsumeBool()) {
    commits = fdp_.ConsumeBool();
    sql = commits ? "COMMIT" : "ROLLBACK";
  } else {
    const std::string name = savepoints_.at(
        fdp_.ConsumeIntegralInRange<std::size_t>(0, savepoints_.size() - 1));
    commits = fdp_.ConsumeBool();
    sql = std::format("{} {}", commits ? "RELEASE" : "ROLLBACK TO", name);
    const auto kept = std::ranges::find(savepoints_, name) + (commits ? 0 : 1);
    savepoints_.erase(kept, savepoints_.end());
  }

  if (commits) {
    const auto commit = Commit(db, sql);
    if (!commit) {
      return false;
    }

    if (!commit->Ok()) {
      Violation("a commit succeeds",
                std::format("{}\n{}", sql, commit->Message));
    }
  } else if (!Expect(db, sql)) {
    return false;
  }

  if (db.IsAutocommit()) {
    savepoints_.clear();
  }

  return Check(db);
}

auto Twin::Maintain(const Connection& db) -> bool {
  std::vector<std::string_view> choices = {
      "ANALYZE",
      "REINDEX",
      "PRAGMA optimize",
  };
  if (db.IsAutocommit()) {
    choices.emplace_back("VACUUM");
  }

  if (schema_.JournalMode == "WAL" && db.IsAutocommit()) {
    choices.emplace_back("PRAGMA wal_checkpoint(TRUNCATE)");
  }

  if (schema_.AutoVacuum == "INCREMENTAL") {
    choices.emplace_back("PRAGMA incremental_vacuum");
  }

  const std::string_view sql = choices.at(
      fdp_.ConsumeIntegralInRange<std::size_t>(0, choices.size() - 1));
  return Expect(db, sql) && Check(db);
}

auto Twin::Alter(const Connection& db) -> bool {
  enum class Kind : std::uint8_t {
    kRenameTable,
    kRenameBody,
    kRenameInline,
    kRenameGroup,
    kRenameOrder,
    kAddColumn,
    kDropColumn,
    kRebuild,
    kRebuildBare,
    kDowngrade,
  };
  constexpr std::array kKinds = {
      Kind::kRenameTable, Kind::kRenameBody,  Kind::kRenameInline,
      Kind::kRenameGroup, Kind::kRenameOrder, Kind::kAddColumn,
      Kind::kDropColumn,  Kind::kRebuild,     Kind::kRebuildBare,
      Kind::kDowngrade,
  };
  const auto body =
      fdp_.ConsumeIntegralInRange<std::size_t>(0, schema_.Bodies.size() - 1);
  const std::string suffix = std::format("_{}", next_name_++);
  const Names smol = Smol();
  const Names plain = Plain();
  const auto both =
      [&](const auto& render) -> std::array<std::vector<std::string>, 2> {
    return {std::vector{render(smol)}, std::vector{render(plain)}};
  };

  std::array<std::vector<std::string>, 2> statements;
  std::function<void()> apply = [] -> void {
  };
  const Kind kind = Pick(fdp_, kKinds);
  const auto rename_key = [&](std::string& column) -> void {
    std::string renamed = column + suffix;
    statements = both([&](const Names& names) -> std::string {
      return std::format("ALTER TABLE {} RENAME COLUMN {} TO {}", names.Quoted,
                         Quote(column), Quote(renamed));
    });
    apply = [&column, renamed = std::move(renamed)] -> void {
      column = renamed;
    };
  };
  // A pass must see a renamed key column before a rebuild drops the index that
  // follows the rename, or smolqlite can no longer find the column.
  if (kind == Kind::kRebuildBare && !ServiceFor(db, kMaxTimeoutMs)) {
    return false;
  }

  switch (kind) {
    case Kind::kDowngrade:
      return Downgrade(db);
    case Kind::kRenameGroup:
      rename_key(schema_.Group);
      break;
    case Kind::kRenameOrder:
      rename_key(schema_.Order);
      break;
    case Kind::kRenameTable:
      statements = {
          std::vector{
              std::format("ALTER TABLE {} RENAME TO {}", smol.Quoted,
                          Quote(smol_prefix_ + suffix)),
          },
          std::vector{
              std::format("ALTER TABLE {} RENAME TO {}", plain.Quoted,
                          Quote(std::string{kPlainTable} + suffix)),
          },
      };
      apply = [&] -> void {
        schema_.Table = smol_prefix_ + suffix;
        plain_table_ = std::string{kPlainTable} + suffix;
      };
      break;
    case Kind::kRenameBody: {
      std::string renamed = schema_.Bodies.at(body).Name + suffix;
      statements = both([&](const Names& names) -> std::string {
        return std::format("ALTER TABLE {} RENAME COLUMN {} TO {}",
                           names.Quoted, names.Read.at(body), Quote(renamed));
      });
      apply = [&, renamed = std::move(renamed)] -> void {
        schema_.Bodies.at(body).Name = renamed;
      };
      break;
    }
    case Kind::kRenameInline: {
      if (!inline_.at(body)) {
        return Read(db);
      }

      std::string renamed = inline_names_.at(body) + suffix;
      statements = {
          std::vector{
              std::format("ALTER TABLE {} RENAME COLUMN {} TO {}", smol.Quoted,
                          smol.Write.at(body), Quote(renamed)),
          },
          // The plain table has no inline column, but renaming its body and
          // back reparses the same schema, so it fails where this rename
          // does when legacy_alter_table left a view stale.
          std::vector{
              std::format("ALTER TABLE {} RENAME COLUMN {} TO {}", plain.Quoted,
                          plain.Write.at(body), Quote(renamed)),
              std::format("ALTER TABLE {} RENAME COLUMN {} TO {}", plain.Quoted,
                          Quote(renamed), plain.Write.at(body)),
          },
      };
      apply = [&, renamed = std::move(renamed)] -> void {
        inline_names_.at(body) = renamed;
      };
      break;
    }
    case Kind::kAddColumn: {
      std::string column = "extra" + suffix;
      statements = both([&](const Names& names) -> std::string {
        return std::format("ALTER TABLE {} ADD COLUMN {} TEXT DEFAULT 'extra'",
                           names.Quoted, Quote(column));
      });
      apply = [&, column = std::move(column)] -> void {
        extra_columns_.push_back(column);
      };
      break;
    }
    case Kind::kDropColumn: {
      if (extra_columns_.empty()) {
        return Read(db);
      }

      const std::string column = extra_columns_.back();
      statements = both([&](const Names& names) -> std::string {
        return std::format("ALTER TABLE {} DROP COLUMN {}", names.Quoted,
                           Quote(column));
      });
      apply = [&] -> void {
        extra_columns_.pop_back();
      };
      break;
    }
    case Kind::kRebuild:
    case Kind::kRebuildBare: {
      auto smol_rebuild = Rebuild(db, smol, kind == Kind::kRebuild);
      auto plain_rebuild = Rebuild(db, plain, true);
      if (!smol_rebuild || !plain_rebuild) {
        return false;
      }

      statements = {*std::move(smol_rebuild), *std::move(plain_rebuild)};
      break;
    }
  }

  if (!Expect(db, "BEGIN")) {
    return false;
  }

  const Outcome smol_outcome = RunAll(db, statements.at(0));
  const Outcome plain_outcome = RunAll(db, statements.at(1));
  if ((!smol_outcome.Ok() && options_.Tolerated(smol_outcome)) ||
      (!plain_outcome.Ok() && options_.Tolerated(plain_outcome))) {
    return false;
  }

  if (smol_outcome.Ok() != plain_outcome.Ok()) {
    Violation("both tables accept or refuse a schema change alike",
              std::format("{}\nsmolqlite: {}\nplain:     {}",
                          Join(statements.at(0), ";\n"), smol_outcome.Message,
                          plain_outcome.Message));
  }

  if (!smol_outcome.Ok()) {
    return Expect(db, "ROLLBACK") && Check(db);
  }

  const auto commit = Commit(db, "COMMIT");
  if (!commit) {
    return false;
  }

  if (!commit->Ok()) {
    Violation("a schema change commits", commit->Message);
  }

  apply();
  // Only the next pass restores the triggers that keep a write from losing
  // packed values.
  if (kind == Kind::kRebuildBare && !ServiceFor(db, kMaxTimeoutMs)) {
    return false;
  }

  return Check(db);
}

auto Twin::RunAll(const Connection& db,
                  std::span<const std::string> statements) const -> Outcome {
  Outcome outcome{.Code = SQLITE_OK, .Message = {}, .Changes = 0, .Rows = {}};
  for (const std::string& statement : statements) {
    outcome = db.Run(statement);
    if (!outcome.Ok()) {
      outcome.Message = std::format("{}\n{}", statement, outcome.Message);
      return outcome;
    }
  }

  return outcome;
}

auto Twin::Rebuild(const Connection& db, const Names& names,
                   bool keep_internal) const
    -> std::optional<std::vector<std::string>> {
  const std::array<Value, 1> table = {Text{names.Table}};
  const auto created = Meta(
      db, "SELECT sql FROM sqlite_schema WHERE type = 'table' AND name = ?",
      table);
  const auto objects = Meta(
      db,
      std::format(
          "SELECT sql FROM sqlite_schema WHERE type IN ('index', 'trigger') "
          "AND tbl_name = ? AND sql IS NOT NULL {} ORDER BY rowid",
          keep_internal ? "" : "AND name NOT GLOB '_smolqlite_*'"),
      table);
  const auto views = Meta(
      db,
      "SELECT name, sql FROM sqlite_schema WHERE type = 'view' ORDER BY rowid");
  const auto columns = Meta(
      db,
      "SELECT name FROM pragma_table_xinfo(?, 'main') WHERE hidden = 0 ORDER "
      "BY cid",
      table);
  if (!created || !objects || !views || !columns) {
    return std::nullopt;
  }

  const std::string head = std::format("CREATE TABLE {}", names.Quoted);
  const std::string& sql = std::get<Text>(created->at(0).at(0)).Bytes;
  if (!sql.starts_with(head)) {
    Violation("the harness finds how it created a table", sql);
  }

  auto copied = *columns |
                std::views::transform([](const Row& column) -> std::string {
                  return Quote(std::get<Text>(column.at(0)).Bytes);
                }) |
                std::ranges::to<std::vector>();
  if (schema_.Shape != Schema::Layout::kWithoutRowid) {
    copied.insert(copied.begin(), "rowid");
  }

  const std::string temporary = Quote(names.Table + "_rebuild");
  const std::string list = Join(copied, ", ");
  std::vector<std::string> statements;
  for (const Row& view : *views) {
    statements.push_back(
        std::format("DROP VIEW {}", Quote(std::get<Text>(view.at(0)).Bytes)));
  }

  statements.push_back(
      std::format("CREATE TABLE {}{}", temporary, sql.substr(head.size())));
  statements.push_back(
      std::format("INSERT INTO {0}({1}) SELECT {1} FROM main.{2}", temporary,
                  list, names.Quoted));
  statements.push_back(std::format("DROP TABLE {}", names.Quoted));
  statements.push_back(
      std::format("ALTER TABLE {} RENAME TO {}", temporary, names.Quoted));
  for (const Row& object : *objects) {
    statements.push_back(std::get<Text>(object.at(0)).Bytes);
  }

  for (const Row& view : *views) {
    statements.push_back(std::get<Text>(view.at(1)).Bytes);
  }

  return statements;
}

auto Twin::BeginRead(const Connection& db) const -> std::optional<OpenRead> {
  const auto rows = Snapshot(db);
  if (!rows) {
    return std::nullopt;
  }

  const std::string sql =
      Render(std::format("SELECT {} FROM {{t}}", Columns()), Smol(), 0);
  auto cursor = db.Query(sql, encoding_);
  if (!cursor) {
    if (options_.Tolerated(cursor.error())) {
      return std::nullopt;
    }

    Violation("a read of a table prepares",
              std::format("{}\n{}", sql, cursor.error().Message));
  }

  OpenRead read{
      .Rows = *std::move(cursor),
      .Expected = {},
      .Returned = {},
      .Held = OpenRead::Promise::kSnapshot,
      .Merged = converted_,
  };
  const Row log_marker = {Text{"log"}};
  for (const Row& row :
       *rows | std::views::take_while(
                   [&](const Row& row) -> bool { return row != log_marker; })) {
    read.Expected.emplace(KeyOf(row), row);
  }

  if (!Advance(read, 1)) {
    return std::nullopt;
  }

  return read;
}

auto Twin::Advance(OpenRead& read, std::size_t rows) const -> bool {
  using enum OpenRead::Promise;
  for (std::size_t stepped = 0; stepped < rows; ++stepped) {
    auto next = read.Rows.Next();
    if (!next) {
      if (read.Held == kNothing || options_.Tolerated(next.error())) {
        return false;
      }

      Violation("a held read keeps reading", next.error().Message);
    }

    if (!*next) {
      if (read.Held == kSnapshot &&
          read.Returned.size() != read.Expected.size()) {
        Violation("a held read returns every row it began with",
                  std::format("{} of {} rows", read.Returned.size(),
                              read.Expected.size()));
      }

      return false;
    }

    if (read.Held == kNothing) {
      continue;
    }

    const Row& row = **next;
    const Row key = KeyOf(row);
    const auto expected = read.Expected.find(key);
    if (expected == read.Expected.end() || expected->second != row) {
      Violation(
          "a held read returns each row as it began",
          Mismatch(std::span{&row, 1}, expected == read.Expected.end()
                                           ? std::span<const Row>{}
                                           : std::span{&expected->second, 1}));
    }

    if (!read.Returned.insert(key).second && read.Held == kSnapshot) {
      Violation("a held read returns each row once",
                Literal(std::span{&key, 1}));
    }
  }

  return true;
}

auto Twin::Copy(const Connection& db) -> bool {
  enum class Kind : std::uint8_t { kVacuumInto, kBackup, kStatements };
  constexpr std::array kKinds = {
      Kind::kVacuumInto,
      Kind::kBackup,
      Kind::kStatements,
  };
  const auto source = Snapshot(db);
  if (!source) {
    return false;
  }

  RemoveCopy();
  const Kind kind = Pick(fdp_, kKinds);
  const auto copied = [&] -> std::optional<Outcome> {
    // SQLite 3.54.1's VACUUM INTO resolves an index's table through TEMP
    // first, so a TEMP decoy steals main's indexes from the copy.
    const bool shadowed = schema_.Decoys == Schema::Decoy::kTemp;
    switch (kind == Kind::kVacuumInto && shadowed ? Kind::kBackup : kind) {
      case Kind::kVacuumInto:
        return db.Run(std::format("VACUUM INTO '{}'", kCopyPath));
      case Kind::kBackup: {
        const auto copy = Open(kCopyPath);
        return copy == nullptr ? std::nullopt
                               : std::optional{db.BackupTo(*copy)};
      }
      case Kind::kStatements: {
        const auto copy = Open(kCopyPath);
        return copy == nullptr ? std::nullopt : CopyByStatements(db, *copy);
      }
    }
  }();
  if (!copied || (!copied->Ok() && options_.Tolerated(*copied))) {
    RemoveCopy();
    return false;
  }

  if (!copied->Ok()) {
    Violation("a database copies", copied->Message);
  }

  const bool checked = [&] -> bool {
    const auto copy = Open(kCopyPath);
    return copy != nullptr && CheckCopy(*copy, *source);
  }();
  RemoveCopy();
  return checked;
}

auto Twin::CopyByStatements(const Connection& source,
                            const Connection& copy) const
    -> std::optional<Outcome> {
  // In the order that a .dump lists them, which puts a merged table before
  // _smolqlite_config.
  const auto tables = Meta(
      source,
      "SELECT name, sql FROM sqlite_schema WHERE type = 'table' AND name NOT "
      "LIKE 'sqlite!_%' ESCAPE '!' ORDER BY rowid");
  const auto others =
      Meta(source,
           "SELECT sql FROM sqlite_schema WHERE type IN ('index', 'trigger', "
           "'view') AND sql IS NOT NULL ORDER BY rowid");
  if (!tables || !others) {
    return std::nullopt;
  }

  std::vector<std::string> statements = {
      Pragma("encoding", schema_.Encoding),
      Pragma("foreign_keys", "OFF"),
      "BEGIN",
  };
  Outcome outcome = RunAll(copy, statements);
  for (const Row& table : *tables) {
    if (outcome.Ok()) {
      outcome = copy.Run(std::get<Text>(table.at(1)).Bytes);
    }

    if (!outcome.Ok()) {
      return outcome;
    }

    outcome = CopyRows(source, copy, std::get<Text>(table.at(0)).Bytes);
  }

  if (!outcome.Ok()) {
    return outcome;
  }

  statements.clear();
  for (const Row& other : *others) {
    statements.push_back(std::get<Text>(other.at(0)).Bytes);
  }

  statements.emplace_back("COMMIT");
  return RunAll(copy, statements);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto Twin::CopyRows(const Connection& source, const Connection& copy,
                    const std::string& table) const -> Outcome {
  const std::array<Value, 1> name = {Text{table}};
  const auto columns = Meta(source,
                            "SELECT name FROM pragma_table_xinfo(?, 'main') "
                            "WHERE hidden = 0 ORDER BY cid",
                            name);
  const auto without_rowid =
      Meta(source, "SELECT wr FROM pragma_table_list(?) WHERE schema = 'main'",
           name);
  if (!columns || !without_rowid) {
    return {.Code = SQLITE_IOERR, .Message = "", .Changes = 0, .Rows = {}};
  }

  auto quoted = *columns |
                std::views::transform([](const Row& column) -> std::string {
                  return Quote(std::get<Text>(column.at(0)).Bytes);
                }) |
                std::ranges::to<std::vector>();
  if (without_rowid->at(0).at(0) == Value{std::int64_t{0}}) {
    quoted.insert(quoted.begin(), "rowid");
  }

  // Text goes across as its bytes in the database's encoding, so neither
  // sqlite's UTF-16 byte order marks nor a round trip through UTF-8 can
  // change it.
  const auto selected =
      quoted |
      std::views::transform([](const std::string& column) -> std::string {
        return std::format("{0}, CAST({0} AS BLOB)", column);
      }) |
      std::ranges::to<std::vector>();
  const auto rows =
      Meta(source, std::format("SELECT {} FROM main.{}", Join(selected, ", "),
                               Quote(table)));
  if (!rows) {
    return {.Code = SQLITE_IOERR, .Message = "", .Changes = 0, .Rows = {}};
  }

  for (const Row& row : *rows) {
    std::vector<Value> params;
    std::vector<std::string> values;
    for (const std::size_t column : std::views::iota(0UZ, quoted.size())) {
      const Value& value = row.at(2 * column);
      const bool text = std::holds_alternative<Text>(value);
      params.push_back(text ? row.at((2 * column) + 1) : value);
      values.push_back(text ? std::format("CAST(?{} AS TEXT)", column + 1)
                            : std::format("?{}", column + 1));
    }

    const Outcome outcome =
        copy.Run(std::format("INSERT INTO {}({}) VALUES ({})", Quote(table),
                             Join(quoted, ", "), Join(values, ", ")),
                 params);
    if (!outcome.Ok()) {
      return outcome;
    }
  }

  return {.Code = SQLITE_OK, .Message = "", .Changes = 0, .Rows = {}};
}

auto Twin::CheckCopy(const Connection& copy, std::span<const Row> source)
    -> bool {
  const auto copied = Snapshot(copy);
  if (!copied) {
    return false;
  }

  if (!std::ranges::equal(*copied, source)) {
    Violation("a copy holds the rows it copied", Mismatch(*copied, source));
  }

  if (!Check(copy) || !Service(copy)) {
    return false;
  }

  if (fdp_.ConsumeBool()) {
    return Tamper(copy, *copied);
  }

  const auto configs = MergedConfigs();
  return configs.empty() || RefuseNewerFormat(copy, configs.front());
}

auto Twin::MergedConfigs() const -> std::vector<std::int64_t> {
  return config_ids_ | std::views::filter([](const auto& config) -> bool {
           return config.has_value();
         }) |
         std::views::transform(
             [](const auto& config) -> std::int64_t { return *config; }) |
         std::ranges::to<std::vector>();
}

auto Twin::StoresDictionary(const Connection& db, std::int64_t config) const
    -> std::optional<bool> {
  const std::array<Value, 1> name = {
      Text{std::format("_smolqlite_{}_dictionaries", config)},
  };
  return Meta(db, "SELECT 1 FROM main.sqlite_schema WHERE name = ?1", name)
      .transform(
          [](const std::vector<Row>& found) -> bool { return !found.empty(); });
}

auto Twin::Tamper(const Connection& copy, std::span<const Row> rows) const
    -> bool {
  const auto configs = MergedConfigs();
  if (configs.empty()) {
    return true;
  }

  const auto config = configs.at(
      fdp_.ConsumeIntegralInRange<std::size_t>(0, configs.size() - 1));
  const std::string chunks =
      "main." + Quote(std::format("_smolqlite_{}_chunks", config));
  const auto stored =
      Meta(copy, std::format("SELECT id, data FROM {}", chunks));
  if (!stored) {
    return false;
  }

  if (stored->empty()) {
    return true;
  }

  if (schema_.Dictionary && fdp_.ConsumeBool() &&
      !TamperDictionary(copy, config)) {
    return false;
  }

  const Row& victim = stored->at(
      fdp_.ConsumeIntegralInRange<std::size_t>(0, stored->size() - 1));
  const auto [sql, params, detectable] =
      ChooseDamage(fdp_, chunks, victim, config);

  if (const Outcome tampered = copy.Run(sql, params); !tampered.Ok()) {
    return !options_.Tolerated(tampered);
  }

  const std::string by_key =
      schema_.Shape == Schema::Layout::kWithoutRowid
          ? std::format(
                "SELECT {} FROM {{t}} WHERE {{g}} IS ?1 AND {{o}} IS ?2",
                Columns())
          : std::format("SELECT {} FROM {{t}} WHERE rowid = ?1", Columns());
  const std::string read = Render(by_key, Smol(), 0);
  for (const Row& row : rows) {
    if (row.size() == 1) {
      break;
    }

    const auto key_columns =
        schema_.Shape == Schema::Layout::kWithoutRowid ? 2 : 1;
    const auto key =
        row | std::views::take(key_columns) |
        std::views::transform([this](const Value& value) -> Value {
          const auto* const text = std::get_if<Text>(&value);
          return text != nullptr && encoding_ == TextEncoding::kUtf16
                     ? Value{Text16{text->Bytes}}
                     : value;
        }) |
        std::ranges::to<std::vector>();
    const Outcome outcome = Run(copy, read, key);
    if (!outcome.Ok() && options_.Tolerated(outcome)) {
      return false;
    }

    if (detectable && outcome.Ok() && outcome.Rows != std::vector<Row>{row}) {
      Violation("a read of a corrupt chunk fails or returns the row as it was",
                Mismatch(outcome.Rows, std::span{&row, 1}));
    }
  }

  constexpr std::array<std::string_view, 2> kChecks = {
      "SELECT smolqlite_service(0)",
      "SELECT count(*) FROM pragma_integrity_check",
  };
  return std::ranges::all_of(kChecks, [&](std::string_view check) -> bool {
    const Outcome outcome = copy.Run(check);
    return outcome.Ok() || !options_.Tolerated(outcome);
  });
}

auto Twin::TamperDictionary(const Connection& copy, std::int64_t config) const
    -> bool {
  const std::string table =
      std::format("main._smolqlite_{}_dictionaries", config);
  // smolqlite creates the table with its first dictionary.
  const auto exists = StoresDictionary(copy, config);
  if (!exists || !*exists) {
    return exists.has_value();
  }

  const auto stored = Meta(copy, std::format("SELECT data FROM {}", table));
  if (!stored || stored->empty()) {
    return stored.has_value();
  }

  std::string data = std::get<Blob>(stored->at(0).at(0)).Bytes;
  if (fdp_.ConsumeBool()) {
    data.resize(fdp_.ConsumeIntegralInRange<std::size_t>(0, data.size()));
  } else {
    char& byte =
        data.at(fdp_.ConsumeIntegralInRange<std::size_t>(0, data.size() - 1));
    byte = byte == '\0' ? '\1' : '\0';
  }

  const std::array<Value, 1> params = {Blob{std::move(data)}};
  return Meta(copy,
              fdp_.ConsumeIntegralInRange(0, 3) == 0
                  ? std::format("DELETE FROM {}", table)
                  : std::format("UPDATE {} SET data = ?1", table),
              params)
      .has_value();
}

auto Twin::Misuse(const Connection& db) -> bool {
  if (!Expect(db, "CREATE TABLE IF NOT EXISTS misuse(x)")) {
    return false;
  }

  enum class Kind : std::uint8_t {
    kMergeAgain,
    kMergeInline,
    kMergeInternal,
    kWhileWriting,
    kWithoutTriggers,
    kReadDirectly,
    kWhileAttached,
  };
  constexpr std::array kKinds = {
      Kind::kMergeAgain,    Kind::kMergeInline,     Kind::kMergeInternal,
      Kind::kWhileWriting,  Kind::kWithoutTriggers, Kind::kReadDirectly,
      Kind::kWhileAttached,
  };
  const Kind kind = Pick(fdp_, kKinds);
  // A service pass with triggers disabled is the one call here that succeeds.
  const std::string_view schema_sql =
      kind == Kind::kWithoutTriggers ? kLastingSchemaSql : kSchemaSql;
  const auto schema = Meta(db, schema_sql);
  const auto rows = Snapshot(db);
  if (!schema || !rows) {
    return false;
  }

  const auto merged = std::views::iota(0UZ, schema_.Bodies.size()) |
                      std::views::filter([this](std::size_t body) -> bool {
                        return inline_.at(body);
                      }) |
                      std::ranges::to<std::vector>();
  const std::string& name =
      schema_.Bodies
          .at(merged.at(
              fdp_.ConsumeIntegralInRange<std::size_t>(0, merged.size() - 1)))
          .Name;
  const auto merge_call = [&](std::string_view column) -> std::array<Value, 3> {
    return {
        Text{schema_.Table},
        Text{std::string{column}},
        Text{OptionsJson(column)},
    };
  };

  bool finished = true;
  switch (kind) {
    case Kind::kWhileAttached:
      finished = !db.IsAutocommit() || WhileAttached(db, merge_call(name));
      break;
    case Kind::kMergeAgain:
      finished =
          Refused(db, "SELECT smolqlite_column(?, ?, ?)", merge_call(name));
      break;
    case Kind::kMergeInline:
      finished = Refused(db, "SELECT smolqlite_column(?, ?, ?)",
                         merge_call(name + "_inline"));
      break;
    case Kind::kMergeInternal:
      finished = MergeInternal(db);
      break;
    case Kind::kWhileWriting:
      finished =
          fdp_.ConsumeBool()
              ? Refused(db, "INSERT INTO misuse(x) SELECT smolqlite_service(0)")
              : Refused(
                    db,
                    "INSERT INTO misuse(x) SELECT smolqlite_column(?, ?, ?)",
                    merge_call(name));
      break;
    case Kind::kWithoutTriggers:
      finished = WithoutTriggers(db, merge_call(name));
      break;
    case Kind::kReadDirectly:
      finished = ReadDirectly(db);
      break;
  }

  if (!finished) {
    return false;
  }

  const auto schema_after = Meta(db, schema_sql);
  const auto rows_after = Snapshot(db);
  if (!schema_after || !rows_after) {
    return false;
  }

  if (*schema_after != *schema || *rows_after != *rows) {
    Violation("a refused call changes nothing", Mismatch(*rows_after, *rows));
  }

  return Check(db);
}

auto Twin::Refused(const Connection& db, std::string_view sql,
                   std::span<const Value> params) const -> bool {
  const Outcome outcome = db.Run(sql, params);
  if (outcome.Ok()) {
    Violation("smolqlite refuses a misuse",
              std::format("{}\nparams:\n{}", sql, ParamsLiteral(params)));
  }

  return !options_.Tolerated(outcome);
}

auto Twin::PlantDictionary(const Connection& db, std::int64_t config) const
    -> bool {
  const std::string table =
      std::format("main._smolqlite_{}_dictionaries", config);
  if (!Expect(db, std::format("CREATE TABLE IF NOT EXISTS {}(id INTEGER "
                              "PRIMARY KEY, data BLOB NOT NULL)",
                              table))) {
    return false;
  }

  const auto& [id, data] = TrainedDictionary();
  const std::array<Value, 2> params = {id, Blob{data}};
  return Meta(db, std::format("INSERT INTO {} VALUES (?1, ?2)", table), params)
      .has_value();
}

auto Twin::Downgrade(const Connection& db) -> bool {
  // Every release so far made the other triggers. _loose came with #51, and the
  // rest of these objects came after it.
  std::vector<std::string> statements = {"BEGIN"};
  for (const std::int64_t config : MergedConfigs()) {
    for (const std::string_view trigger : {
             "newest_delete",
             "reuse_insert",
             "insert",
             "move",
             "loose_update",
             "loose_insert",
             "loose_delete",
         }) {
      statements.push_back(std::format(
          "DROP TRIGGER IF EXISTS main._smolqlite_{}_{}", config, trigger));
    }

    statements.push_back(
        std::format("DROP TABLE IF EXISTS main._smolqlite_{}_loose", config));
    statements.push_back(
        std::format("DROP TABLE IF EXISTS main._smolqlite_{}_sweep", config));
  }

  statements.emplace_back("COMMIT");
  if (const Outcome outcome = RunAll(db, statements); !outcome.Ok()) {
    Violation("an older release's objects are restored", outcome.Message);
  }

  // sqlite can't drop a column from every schema that the fuzzer makes. The
  // chunks look as old without their counts.
  for (const std::int64_t config : MergedConfigs()) {
    const std::string chunks = std::format("main._smolqlite_{}_chunks", config);
    if (!db.Run(std::format("ALTER TABLE {} DROP COLUMN row_count", chunks))
             .Ok()) {
      static_cast<void>(
          db.Run(std::format("UPDATE {} SET row_count = NULL", chunks)));
    }
  }

  return Check(db);
}

auto Twin::WriteBulk(const Connection& db) -> bool {
  constexpr int kMinRows = 300;
  constexpr int kMaxRows = 700;
  constexpr int kGroupRows = 16;
  const int rows = fdp_.ConsumeIntegralInRange(kMinRows, kMaxRows);
  const auto seed = fdp_.ConsumeIntegral<std::int64_t>();
  const auto first =
      std::int64_t{fdp_.ConsumeIntegral<std::uint16_t>()} + kOrders;
  std::string columns = "{g}, {o}";
  std::string values = std::format("1000 + i / {}, ?2 + i", kGroupRows);
  if (schema_.Sequence) {
    columns += ", seq";
    values += ", ?3 + i";
  }

  for (const std::size_t body : std::views::iota(0UZ, schema_.Bodies.size())) {
    values += std::format(", fuzz_phrase(?1 + i * 2 + {}, 4096)", body);
  }

  const Statement statement{
      .Sql = std::format(
          "WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n "
          "WHERE i + 1 < {}) INSERT OR REPLACE INTO {{t}}({}, {{W}}) SELECT {} "
          "FROM n",
          rows, columns, values),
      .Params = {seed / 4, first, next_sequence_},
      .Body = 0,
      .Key = std::nullopt,
  };
  next_sequence_ += rows;
  return Pair(db, statement);
}

auto Twin::Ages(const Connection& db) const -> bool {
  const auto ageless = Meta(
      db, std::format(
              "SELECT 1 FROM (SELECT count(*) AS rows, max({}) AS newest "
              "FROM main.{}) WHERE rows > 0 AND newest IS NULL",
              Quote(schema_.Counter.value_or("rowid")), Quote(schema_.Table)));
  if (!ageless) {
    Violation("a finished database reads", "");
  }

  return ageless->empty();
}

auto Twin::LostRows(const Connection& db) const -> bool {
  const auto& configs = config_ids_ | std::views::enumerate;
  return std::ranges::any_of(configs, [&](const auto& entry) -> bool {
    const auto& [body, config] = entry;
    if (!config) {
      return false;
    }

    // Passes leave a table alone if it has neither rows nor chunks, so an older
    // release's chunks table may still lack the counts.
    const auto counts = Meta(
        db, std::format("SELECT 1 FROM pragma_table_info('_smolqlite_{}_chunks'"
                        ", 'main') WHERE name = 'row_count'",
                        *config));
    const std::string_view count =
        counts && !counts->empty() ? "ifnull(row_count, 1)" : "1";
    const auto lost = Meta(
        db,
        std::format("SELECT 1 FROM main._smolqlite_{0}_chunks AS chunk WHERE "
                    "{5} > (SELECT count(*) FROM main.{1} AS row "
                    "WHERE row.{2} = chunk.grp AND row.{2} = chunk.grp COLLATE "
                    "BINARY AND row.{3} BETWEEN first_ord AND last_ord AND "
                    "row.{4} IS x'') LIMIT 1",
                    *config, Quote(schema_.Table), Quote(schema_.Group),
                    Quote(schema_.Order),
                    Quote(inline_names_.at(static_cast<std::size_t>(body))),
                    count));
    if (!lost) {
      Violation("a finished database reads", "");
    }

    return !lost->empty();
  });
}

void Twin::RunIdlePasses(const Connection& db) const {
  // The first pass records the newest rows' counters, and the second one packs
  // those rows. Dropping a chunk of dead rows can free the loose rows that it
  // spanned, so the third pass packs those and the fourth one promotes them.
  constexpr int kPasses = 4;
  for (int pass = 0; pass < kPasses; ++pass) {
    if (!Elapse(db, kDayMs) || !ServiceFor(db, kMaxTimeoutMs)) {
      Violation("a finishing pass runs without faults", "");
    }
  }
}

void Twin::Finish(const Connection& db) {
  RunIdlePasses(db);
  // Rows only age by their counter, so a table without one is never idle.
  if (!Ages(db)) {
    return;
  }

  // A pass only checks a few chunks for rows that REPLACE deleted.
  constexpr int kMaxSweeps = 100;
  for (int sweep = 0; LostRows(db); ++sweep) {
    if (sweep == kMaxSweeps) {
      Violation("the passes find every lost row", "");
    }

    RunIdlePasses(db);
  }

  const auto query = [&](const std::string& sql) -> std::vector<Row> {
    auto rows = Meta(db, sql);
    if (!rows) {
      Violation("a finished database reads", sql);
    }

    return *std::move(rows);
  };
  for (const auto& [body, config] : std::views::enumerate(config_ids_)) {
    if (!config) {
      continue;
    }

    const std::string prefix = std::format("main._smolqlite_{}", *config);
    const std::string chunks_sql = std::format(
        "SELECT id, tier, first_ord, last_ord FROM {}_chunks ORDER BY id",
        prefix);
    const auto dead = query(std::format("SELECT * FROM {}_dead", prefix));
    if (!dead.empty()) {
      Violation("an idle table keeps no dead row", Literal(dead));
    }

    const std::array<Value, 1> tiers = {Text{schema_.Tiers}};
    const auto early = Meta(db,
                            std::format("SELECT id, tier FROM {}_chunks WHERE "
                                        "tier < json_array_length(?1) - 1",
                                        prefix),
                            tiers);
    if (!early || !early->empty()) {
      Violation("an idle table keeps every chunk in the last tier",
                early ? Literal(*early) : "");
    }

    RequireLooseRowsStayLoose(db, static_cast<std::size_t>(body), *config);
    const auto chunks = query(chunks_sql);
    if (!Elapse(db, kDayMs) || !ServiceFor(db, kMaxTimeoutMs)) {
      Violation("a finishing pass runs without faults", "");
    }

    if (query(chunks_sql) != chunks) {
      Violation("a pass over an idle table rewrites nothing",
                Mismatch(query(chunks_sql), chunks));
    }
  }
}

void Twin::RequireLooseRowsStayLoose(const Connection& db, std::size_t body,
                                     std::int64_t config) const {
  // Chunks never overlap, so a loose row that a chunk spans stays loose, and
  // the loose rows between two chunks only ever pack with each other. A group
  // without a counter never ages.
  const std::string sql = std::format(
      "WITH loose AS MATERIALIZED (SELECT {0} AS grp, {1} AS ord, {2} AS body, "
      "(SELECT count(*) FROM main._smolqlite_{4}_chunks AS chunk WHERE "
      "chunk.grp = +{3}.{0} AND chunk.first_ord <= {3}.{1}) AS gap, "
      "EXISTS (SELECT 1 FROM main._smolqlite_{4}_chunks AS chunk WHERE "
      "chunk.grp = +{3}.{0} AND {3}.{1} BETWEEN chunk.first_ord AND "
      "chunk.last_ord) AS spanned, "
      "max({5}) OVER (PARTITION BY {0} COLLATE BINARY) AS newest FROM "
      "main.{3} WHERE typeof({2}) IN ('text', 'blob') AND {2} IS NOT x'') "
      "SELECT dense_rank() OVER (ORDER BY grp COLLATE BINARY, gap), ord, "
      "CAST(body AS BLOB), typeof(body) = 'text' FROM loose WHERE NOT spanned "
      "AND newest IS NOT NULL",
      Quote(schema_.Group), Quote(schema_.Order), Quote(inline_names_.at(body)),
      Quote(schema_.Table), config, Quote(schema_.Counter.value_or("rowid")));
  const auto loose = Meta(db, sql);
  if (!loose) {
    Violation("loose rows read", sql);
  }

  RemoveCopy();
  {
    const auto probe = Open(kCopyPath);
    const std::array<Value, 1> tiers = {Text{schema_.Tiers}};
    probe->Exec(
        "CREATE TABLE probe(grp NOT NULL, ord INTEGER NOT NULL, body, "
        "UNIQUE(grp, ord))");
    const Outcome merged = probe->Run(
        "SELECT smolqlite_column('probe', 'body', json_object('group', 'grp', "
        "'order', 'ord', 'tiers', json_array(json_set(json_extract(?1, "
        "'$[0]'), '$.idle_time_ms', 0))))",
        tiers);
    if (!merged.Ok()) {
      Violation("a probe table merges", merged.Message);
    }

    if (StoresDictionary(db, config).value_or(false)) {
      const auto rows = Meta(
          db,
          std::format("SELECT id, data FROM main._smolqlite_{}_dictionaries",
                      config));
      probe->Exec(
          "CREATE TABLE _smolqlite_1_dictionaries(id INTEGER PRIMARY KEY, data "
          "BLOB NOT NULL)");
      for (const Row& row : rows.value_or(std::vector<Row>{})) {
        static_cast<void>(
            Meta(*probe,
                 "INSERT INTO _smolqlite_1_dictionaries VALUES (?1, ?2)", row));
      }

      // A pass over a table without chunks drops its dictionary.
      probe->Exec(
          "INSERT INTO _smolqlite_1_chunks(grp, first_ord, last_ord, tier, "
          "data, idle_since_ms) VALUES (-1, 0, 0, 0, x'', 0)");
    }

    probe->Exec("BEGIN");
    for (const Row& row : *loose) {
      const Outcome inserted = probe->Run(
          "INSERT INTO probe(grp, ord, body_inline) VALUES (?1, ?2, iif(?4, "
          "CAST(?3 AS TEXT), ?3))",
          row);
      if (!inserted.Ok()) {
        Violation("a loose row copies", inserted.Message);
      }
    }

    probe->Exec("COMMIT");
    const std::array<Value, 1> timeout = {kMaxTimeoutMs};
    const Outcome service = probe->Run("SELECT smolqlite_service(?1)", timeout);
    const Outcome packed =
        probe->Run("SELECT grp, ord FROM probe WHERE body_inline IS x''");
    if (!service.Ok() || !packed.Ok() || !packed.Rows.empty()) {
      Violation(
          "an idle row stays loose only if a chunk would not shrink it",
          std::format("{}{}{} loose rows\n{}", service.Message, packed.Message,
                      loose->size(), Literal(packed.Rows)));
    }
  }

  RemoveCopy();
}

auto Twin::WhileAttached(const Connection& db,
                         std::span<const Value> merge_call) const -> bool {
  constexpr std::string_view kRefusal = "another database is attached";
  if (!Expect(db, "ATTACH ':memory:' AS other")) {
    return false;
  }

  const bool refused =
      Refused(db, "SELECT smolqlite_service(0)") &&
      Refused(db, "SELECT smolqlite_column(?, ?, ?)", merge_call);
  const auto read = [&](const Names& names) -> Outcome {
    return Run(db, Render(std::format("SELECT {} FROM {{t}} ORDER BY {}",
                                      Columns(), Ordering()),
                          names, 0));
  };
  const Outcome smol = read(Smol());
  const Outcome plain = read(Plain());
  if (smol.Ok()
          ? smol.Rows != plain.Rows
          : !options_.Tolerated(smol) && !smol.Message.contains(kRefusal)) {
    Violation(
        "a read with a database attached is right or refused",
        std::format("{}\n{}", smol.Message, Mismatch(smol.Rows, plain.Rows)));
  }

  return Expect(db, "DETACH other") && refused;
}

auto Twin::RefuseNewerFormat(const Connection& copy, std::int64_t config) const
    -> bool {
  constexpr std::string_view kRefusal = "upgrade smolqlite";
  if (!Expect(copy, std::format("UPDATE main._smolqlite_config SET format = "
                                "format + 1 WHERE id = {}",
                                config))) {
    return false;
  }

  const std::string read = std::format(
      "SELECT _smolqlite_read({}, x'', grp, first_ord) FROM "
      "main._smolqlite_{}_chunks LIMIT 1",
      config, config);
  const std::array statements = {
      std::string{"SELECT smolqlite_service(0)"},
      read,
  };
  return std::ranges::all_of(statements, [&](const std::string& sql) -> bool {
    const Outcome outcome = copy.Run(sql);
    if (!outcome.Ok() && options_.Tolerated(outcome)) {
      return false;
    }

    if (outcome.Ok() ? sql != read || !outcome.Rows.empty()
                     : !outcome.Message.contains(kRefusal)) {
      Violation("smolqlite refuses a newer format",
                std::format("{}\n{}", sql, outcome.Message));
    }

    return true;
  });
}

auto Twin::ReadsMarkedText(const Connection& db, const Value& config) const
    -> bool {
  constexpr std::array<std::string_view, 2> kMarks = {"\xff\xfe", "\xfe\xff"};
  const std::array<Value, 2> params = {
      config,
      Blob{std::string{Pick(fdp_, kMarks)} + "a" + std::string(1, '\0')},
  };
  const Outcome outcome = db.Run(
      "SELECT CAST(_smolqlite_read(?1, CAST(?2 AS TEXT), 0, 0) AS BLOB) IS ?2",
      params);
  if (!outcome.Ok()) {
    return !options_.Tolerated(outcome);
  }

  if (outcome.Rows != std::vector<Row>{{std::int64_t{1}}}) {
    Violation("_smolqlite_read keeps a leading byte order mark",
              ParamsLiteral(params));
  }

  return true;
}

auto Twin::MergeInternal(const Connection& db) const -> bool {
  const auto configs = Meta(db, "SELECT id FROM main._smolqlite_config");
  if (!configs) {
    return false;
  }

  const auto config = std::get<std::int64_t>(
      configs
          ->at(fdp_.ConsumeIntegralInRange<std::size_t>(0, configs->size() - 1))
          .at(0));
  struct Internal {
    std::string_view Table;
    std::string_view Column;
    std::string_view Group;
    std::string_view Order;
  };
  constexpr std::array kInternals = {
      Internal{
          .Table = "config",
          .Column = "options",
          .Group = "tbl",
          .Order = "id",
      },
      Internal{
          .Table = "loose",
          .Column = "counter",
          .Group = "grp",
          .Order = "next_ord",
      },
      Internal{
          .Table = "chunks",
          .Column = "data",
          .Group = "grp",
          .Order = "first_ord",
      },
      Internal{
          .Table = "dead",
          .Column = "grp",
          .Group = "ord",
          .Order = "rowid",
      },
      Internal{
          .Table = "checkpoints",
          .Column = "counter",
          .Group = "time_ms",
          .Order = "rowid",
      },
  };
  const Internal& internal = Pick(fdp_, kInternals);
  const std::string options = std::format(
      R"({{"group": {}, "order": {}, "tiers": {}}})",
      JsonString(internal.Group), JsonString(internal.Order),
      R"([{"idle_time_ms": 0, "chunk_size_bytes": 4096, "level": 1}])");
  const std::array<Value, 3> params = {
      Text{
          internal.Table == "config"
              ? "_smolqlite_config"
              : std::format("_smolqlite_{}_{}", config, internal.Table),
      },
      Text{std::string{internal.Column}},
      Text{options},
  };
  return Refused(db, "SELECT smolqlite_column(?, ?, ?)", params);
}

auto Twin::WithoutTriggers(const Connection& db,
                           std::span<const Value> merge_call) const -> bool {
  db.Configure(SQLITE_DBCONFIG_ENABLE_TRIGGER, false);
  const bool refused =
      Refused(db, "SELECT smolqlite_column(?, ?, ?)", merge_call);
  const Outcome service =
      refused
          ? db.Run("SELECT smolqlite_service(0)")
          : Outcome{.Code = SQLITE_OK, .Message = {}, .Changes = 0, .Rows = {}};
  const bool left_off = !db.TriggersEnabled();
  db.Configure(SQLITE_DBCONFIG_ENABLE_TRIGGER, true);
  if (!left_off) {
    Violation("smolqlite_service leaves disabled triggers disabled",
              service.Message);
  }

  if (!service.Ok() && !options_.Tolerated(service)) {
    Violation("smolqlite_service succeeds with triggers disabled",
              std::format("{} ({})", service.Message, service.Code));
  }

  return refused && service.Ok();
}

auto Twin::ReadDirectly(const Connection& db) const -> bool {
  constexpr std::int64_t kNoSuchConfig = 999;
  const auto configs = Meta(db, "SELECT id FROM main._smolqlite_config");
  if (!configs) {
    return false;
  }

  const Value inline_value = BodyValue(fdp_);
  const std::array<Value, 4> params = {
      fdp_.ConsumeBool() ? configs
                               ->at(fdp_.ConsumeIntegralInRange<std::size_t>(
                                   0, configs->size() - 1))
                               .at(0)
                         : Value{kNoSuchConfig},
      inline_value,
      GroupValue(fdp_),
      OrderValue(fdp_, Orders::kAny),
  };
  if (encoding_ == TextEncoding::kUtf16 && !ReadsMarkedText(db, params.at(0))) {
    return false;
  }

  const std::string_view sql = "SELECT _smolqlite_read(?1, ?2, ?3, ?4) IS ?2";
  const Outcome outcome = db.Run(sql, params);
  if (!outcome.Ok()) {
    return !options_.Tolerated(outcome);
  }

  if (inline_value != Value{Blob{}} &&
      outcome.Rows != std::vector<Row>{{std::int64_t{1}}}) {
    Violation("_smolqlite_read returns a loose value as it is",
              ParamsLiteral(params));
  }

  return true;
}

void Twin::Settle(const Connection& db) {
  if (!db.IsAutocommit()) {
    if (const Outcome outcome = db.Run("ROLLBACK"); !outcome.Ok()) {
      Violation("a rollback succeeds once faults stop", outcome.Message);
    }
  }

  Forget();
  Resync(db);
}

void Twin::Forget() {
  savepoints_.clear();
  pending_ = committed_;
}

void Twin::Resync(const Connection& db) {
  const Outcome configs =
      db.Run("SELECT id, tbl, col FROM main._smolqlite_config");
  converted_ = true;
  for (const auto& [index, body] : std::views::enumerate(schema_.Bodies)) {
    const auto body_index = static_cast<std::size_t>(index);
    const auto& known = config_ids_.at(body_index);
    const auto config =
        std::ranges::find_if(configs.Rows, [&](const Row& row) -> bool {
          return known ? row.at(0) == Value{*known}
                       : row.at(1) == Value{Text{schema_.Table}} &&
                             row.at(2) == Value{Text{body.Name}};
        });
    const bool is_inline = configs.Ok() && config != configs.Rows.end();
    inline_.at(body_index) = is_inline;
    config_ids_.at(body_index) =
        is_inline ? std::optional{std::get<std::int64_t>(config->at(0))}
                  : std::nullopt;
    converted_ = converted_ && (!body.Merged || is_inline);
  }

  if (!interrupted_) {
    return;
  }

  const auto schema = Meta(db, kSchemaSql);
  if (!schema) {
    Violation("sqlite_schema reads without faults", "");
  }

  if (!inline_.at(interrupted_->Body) &&
      !std::ranges::contains(interrupted_->Schemas, *schema)) {
    Violation("an interrupted smolqlite_column commits or changes nothing",
              Mismatch(*schema, interrupted_->Schemas.front()));
  }

  interrupted_.reset();
  if (converted_ && !CreateLateObjects(db)) {
    Violation("late objects are created without faults", "");
  }
}

auto Twin::Check(const Connection& db) const -> bool {
  if (!db.TriggersEnabled()) {
    Violation("triggers stay enabled", "");
  }

  if (!Snapshot(db)) {
    return false;
  }

  const auto integrity =
      Meta(db,
           "SELECT group_concat(integrity_check, char(10)) FROM "
           "pragma_integrity_check");
  if (!integrity) {
    return false;
  }

  if (*integrity != std::vector<Row>{{Text{"ok"}}}) {
    const auto* const report = std::get_if<Text>(&integrity->front().front());
    const std::string detail =
        report != nullptr ? report->Bytes : Literal(*integrity);
    // integrity_check reports a page it could not read as a finding, so a
    // fault that fired while it ran reaches here as a successful query.
    if (options_.Tolerated({
            .Code = SQLITE_IOERR,
            .Message = detail,
            .Changes = 0,
            .Rows = {},
        })) {
      return false;
    }

    Violation("the database passes PRAGMA integrity_check", detail);
  }

  return !std::ranges::any_of(inline_, std::identity{}) || CheckInternals(db);
}

auto Twin::Snapshot(const Connection& db) const
    -> std::optional<std::vector<Row>> {
  auto smol = Dump(db, Smol());
  const auto plain = Dump(db, Plain());
  if (!smol || !plain) {
    return std::nullopt;
  }

  if (*smol != *plain) {
    Violation("the smolqlite and plain tables hold the same rows",
              Mismatch(*smol, *plain));
  }

  return smol;
}

auto Twin::CheckInternals(const Connection& db) const -> bool {
  auto merged = std::views::iota(0UZ, schema_.Bodies.size()) |
                std::views::filter([this](std::size_t body) -> bool {
                  return inline_.at(body) && config_ids_.at(body);
                });
  return std::ranges::all_of(merged, [&](std::size_t body) -> bool {
    const auto config_id = *config_ids_.at(body);
    const std::string chunks =
        "main." + Quote(std::format("_smolqlite_{}_chunks", config_id));
    const std::string dead =
        "main." + Quote(std::format("_smolqlite_{}_dead", config_id));

    const auto overlap =
        Meta(db, std::format("SELECT a.id, b.id FROM {0} AS a JOIN {0} AS b ON "
                             "a.grp = b.grp AND a.id < b.id AND a.first_ord <= "
                             "b.last_ord AND b.first_ord <= a.last_ord LIMIT 1",
                             chunks));
    if (!overlap) {
      return false;
    }

    if (!overlap->empty()) {
      Violation("chunks of one group never overlap", Literal(*overlap));
    }

    // Writing x'' over a packed x'' leaves the key dead under a row that reads
    // x'' from its chunk. Reclaiming keeps every row marked packed, so that
    // row still reads x''.
    const auto resurrectable = Meta(
        db,
        std::format("SELECT dead.grp, dead.ord FROM {0} JOIN {1} AS dead "
                    "ON dead.grp = {0}.{2} AND dead.ord = {0}.{3} WHERE "
                    "{0}.{4} IS x'' AND {0}.{5} IS NOT x'' LIMIT 1",
                    "main." + Quote(schema_.Table), dead, Quote(schema_.Group),
                    Quote(schema_.Order), Quote(inline_names_.at(body)),
                    Quote(schema_.Bodies.at(body).Name)));
    if (!resurrectable) {
      return false;
    }

    if (!resurrectable->empty()) {
      Violation("no packed row is marked dead", Literal(*resurrectable));
    }

    return true;
  });
}

void Twin::Recovered(const Connection& db) {
  const auto plain = Dump(db, Plain());
  if (!plain) {
    Violation("a recovered database reads", "");
  }

  if (*plain != committed_ && *plain != pending_) {
    Violation("a crash keeps every committed write and no other",
              Mismatch(*plain, committed_));
  }

  committed_ = *plain;
  Forget();
  Resync(db);
  if (converted_ && !CreateLateObjects(db)) {
    Violation("late objects are created without faults", "");
  }

  if (!Check(db)) {
    Violation("a recovered database checks without faults", "");
  }
}

}  // namespace smolqlite::fuzz
