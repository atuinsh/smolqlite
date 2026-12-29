#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <compare>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "fuzz/connection.hpp"

using smolqlite::fuzz::Blob;
using smolqlite::fuzz::Connection;
using smolqlite::fuzz::Literal;
using smolqlite::fuzz::Outcome;
using smolqlite::fuzz::Row;
using smolqlite::fuzz::Text;
using smolqlite::fuzz::Value;
using smolqlite::fuzz::Violation;

namespace {

constexpr std::string_view kOptions = R"({
  "group": "grp",
  "order": "ord",
  "tiers": [
    {"idle_time_ms": 0, "chunk_size_bytes": 4096, "level": 1},
    {"idle_time_ms": 200, "chunk_size_bytes": 32768, "level": 3}
  ],
  "cache_size_bytes": 65536
})";
constexpr int kBusyTimeoutMs = 60'000;
constexpr int kGroupsPerWorker = 6;
constexpr int kServiceTimeoutMs = 20;
constexpr std::uint64_t kWorkerSeedStride = 1'000;

using Key = std::pair<Value, std::int64_t>;
using Rows = std::map<Key, Value>;

/// What a run does: for how long, with how many writers, from which seed, in
/// which directory.
struct Settings {
  std::chrono::seconds Duration{5};
  int Workers = 4;
  std::uint64_t Seed = 0;
  std::filesystem::path Directory;
};

[[nodiscard]] auto Spelled(const Value& value) -> std::string {
  if (const auto* const integer = std::get_if<std::int64_t>(&value)) {
    return std::format("i{}", *integer);
  }

  return std::format("t{}", std::get<Text>(value).Bytes);
}

/// The bytes every body of the row at `key` starts with, so a read can tell
/// which row a body belongs to.
[[nodiscard]] auto Prefix(const Value& group, std::int64_t ord) -> std::string {
  return std::format("{}#{}#", Spelled(group), ord);
}

[[nodiscard]] auto BodyBytes(const Value& body) -> std::string_view {
  if (const auto* const text = std::get_if<Text>(&body)) {
    return text->Bytes;
  }

  if (const auto* const blob = std::get_if<Blob>(&body)) {
    return blob->Bytes;
  }

  return {};
}

[[nodiscard]] auto Utf8(const std::filesystem::path& path) -> std::string {
  const std::u8string text = path.u8string();
  return {text.begin(), text.end()};
}

[[nodiscard]] auto Open(const Settings& settings)
    -> std::unique_ptr<Connection> {
  auto db = std::make_unique<Connection>(
      Utf8(settings.Directory / "soak.db").c_str());
  db->Exec(std::format("PRAGMA busy_timeout = {}; PRAGMA synchronous = NORMAL",
                       kBusyTimeoutMs));
  return db;
}

[[nodiscard]] auto IsBusy(const Outcome& outcome) -> bool {
  return outcome.PrimaryCode() == SQLITE_BUSY;
}

void Require(const Outcome& outcome, std::string_view what) {
  if (!outcome.Ok()) {
    Violation(what, outcome.Message);
  }
}

/// Check that every row of `rows`, read as `grp, ord, body`, holds a body
/// that names its own row.
void RequireOwnBodies(std::span<const Row> rows) {
  for (const Row& row : rows) {
    const std::string prefix =
        Prefix(row.at(0), std::get<std::int64_t>(row.at(1)));
    if (!BodyBytes(row.at(2)).starts_with(prefix)) {
      Violation("every row reads back its own body",
                Literal(std::span{&row, 1}));
    }
  }
}

/// One writer: it owns its groups, so it knows exactly what they hold.
class Worker final {
 public:
  Worker(const Settings& settings, int index)
      : settings_(&settings),
        rng_((settings.Seed * kWorkerSeedStride) +
             static_cast<std::uint64_t>(index)) {
    for (int group = 0; group < kGroupsPerWorker; ++group) {
      groups_.push_back(
          group % 2 == 0
              ? Value{std::int64_t{(index * kGroupsPerWorker) + group}}
              : Value{Text{std::format("w{}-{}", index, group)}});
    }
  }

  void Run(std::chrono::steady_clock::time_point deadline) {
    db_ = Open(*settings_);
    while (std::chrono::steady_clock::now() < deadline) {
      Step();
      ++steps_;
    }

    db_.reset();
  }

  [[nodiscard]] auto Expected() const -> const Rows& { return committed_; }
  [[nodiscard]] auto Steps() const -> std::uint64_t { return steps_; }

 private:
  void Step() {
    enum class Kind : std::uint8_t {
      kInsert,
      kUpdate,
      kDelete,
      kReadOne,
      kReadGroup,
      kService,
      kReopen,
      kCheckpoint,
      kReadAll,
    };
    constexpr std::array kKinds = {
        Kind::kInsert,  Kind::kInsert,    Kind::kInsert,     Kind::kInsert,
        Kind::kUpdate,  Kind::kUpdate,    Kind::kDelete,     Kind::kReadOne,
        Kind::kReadOne, Kind::kReadGroup, Kind::kReadGroup,  Kind::kService,
        Kind::kService, Kind::kReopen,    Kind::kCheckpoint, Kind::kReadAll,
    };
    switch (kKinds.at(std::uniform_int_distribution<std::size_t>{
        0, kKinds.size() - 1}(rng_))) {
      case Kind::kInsert:
        Write([this](Rows& rows) -> Outcome { return Insert(rows); });
        break;
      case Kind::kUpdate:
        Write([this](Rows& rows) -> Outcome { return Update(rows); });
        break;
      case Kind::kDelete:
        Write([this](Rows& rows) -> Outcome { return Delete(rows); });
        break;
      case Kind::kReadOne:
        ReadOne();
        break;
      case Kind::kReadGroup:
        ReadGroup();
        break;
      case Kind::kService:
        Service();
        break;
      case Kind::kReopen:
        db_ = Open(*settings_);
        break;
      case Kind::kCheckpoint:
        Checkpoint();
        break;
      case Kind::kReadAll:
        ReadAll();
        break;
    }
  }

  [[nodiscard]] auto PickGroup() -> const Value& {
    return groups_.at(std::uniform_int_distribution<std::size_t>{
        0, groups_.size() - 1}(rng_));
  }

  [[nodiscard]] auto PickKey(const Rows& rows) -> std::optional<Key> {
    if (rows.empty()) {
      return std::nullopt;
    }

    auto row = rows.begin();
    std::advance(row, std::uniform_int_distribution<std::size_t>{
                          0, rows.size() - 1}(rng_));
    return row->first;
  }

  [[nodiscard]] auto Body(const Value& group, std::int64_t ord) -> Value {
    constexpr std::size_t kLargeBytes = 64UZ * 1024;
    constexpr std::size_t kSmallBytes = 2048;
    constexpr std::string_view kFill = "abcdefg";
    std::string bytes = std::format("{}{}#", Prefix(group, ord), ++version_);
    const bool large = std::uniform_int_distribution{0, 31}(rng_) == 0;
    const auto size = std::uniform_int_distribution<std::size_t>{
        0, large ? kLargeBytes : kSmallBytes}(rng_);
    const bool random = std::uniform_int_distribution{0, 3}(rng_) == 0;
    for (std::size_t index = 0; index < size; ++index) {
      bytes +=
          random ? static_cast<char>(rng_()) : kFill.at(index % kFill.size());
    }

    return random ? Value{Blob{std::move(bytes)}}
                  : Value{Text{std::move(bytes)}};
  }

  /// Run `change` in a write transaction and keep what it did once it
  /// commits.
  template <typename Change>
  void Write(Change change) {
    if (const Outcome begin = db_->Run("BEGIN IMMEDIATE"); !begin.Ok()) {
      if (IsBusy(begin)) {
        return;
      }

      Violation("a write transaction begins", begin.Message);
    }

    Rows pending = committed_;
    const Outcome changed = change(pending);
    if (!changed.Ok()) {
      Require(db_->Run("ROLLBACK"), "a failed write rolls back");
      if (IsBusy(changed)) {
        return;
      }

      Violation("a write succeeds", changed.Message);
    }

    const Outcome commit = db_->Run("COMMIT");
    if (!commit.Ok()) {
      if (IsBusy(commit)) {
        Require(db_->Run("ROLLBACK"), "a busy commit rolls back");
        return;
      }

      Violation("a write commits", commit.Message);
    }

    committed_ = std::move(pending);
  }

  [[nodiscard]] auto Insert(Rows& rows) -> Outcome {
    const auto count = std::uniform_int_distribution{1, 16}(rng_);
    Outcome outcome{.Code = SQLITE_OK, .Message = {}, .Changes = 0, .Rows = {}};
    for (int row = 0; row < count && outcome.Ok(); ++row) {
      const Value& group = PickGroup();
      std::int64_t& next = next_ord_[Spelled(group)];
      const bool reuse = std::uniform_int_distribution{0, 7}(rng_) == 0;
      const std::int64_t ord =
          reuse && next > 0
              ? std::uniform_int_distribution<std::int64_t>{0, next - 1}(rng_)
              : next++;
      Value body = Body(group, ord);
      const std::array<Value, 3> params = {group, Value{ord}, body};
      outcome = db_->Run(
          "INSERT INTO soak(grp, ord, body_inline) VALUES (?1, ?2, ?3) ON "
          "CONFLICT(grp, ord) DO UPDATE SET body_inline = "
          "excluded.body_inline",
          params);
      rows.insert_or_assign(Key{group, ord}, std::move(body));
    }

    return outcome;
  }

  [[nodiscard]] auto Update(Rows& rows) -> Outcome {
    const auto key = PickKey(rows);
    if (!key) {
      return {.Code = SQLITE_OK, .Message = {}, .Changes = 0, .Rows = {}};
    }

    Value body = Body(key->first, key->second);
    const std::array<Value, 3> params = {body, key->first, Value{key->second}};
    rows.insert_or_assign(*key, std::move(body));
    return db_->Run(
        "UPDATE soak SET body_inline = ?1 WHERE grp = ?2 AND ord = ?3", params);
  }

  [[nodiscard]] auto Delete(Rows& rows) -> Outcome {
    const auto key = PickKey(rows);
    if (!key) {
      return {.Code = SQLITE_OK, .Message = {}, .Changes = 0, .Rows = {}};
    }

    const auto span = std::uniform_int_distribution<std::int64_t>{0, 8}(rng_);
    const std::array<Value, 3> params = {
        key->first,
        Value{key->second},
        Value{key->second + span},
    };
    std::erase_if(rows, [&](const auto& row) -> bool {
      return row.first.first == key->first && row.first.second >= key->second &&
             row.first.second <= key->second + span;
    });
    return db_->Run("DELETE FROM soak WHERE grp = ?1 AND ord BETWEEN ?2 AND ?3",
                    params);
  }

  void ReadOne() {
    const auto key = PickKey(committed_);
    if (!key) {
      return;
    }

    const std::array<Value, 2> params = {key->first, Value{key->second}};
    const Outcome read =
        db_->Run("SELECT body FROM soak WHERE grp = ?1 AND ord = ?2", params);
    Require(read, "a point read succeeds");
    if (read.Rows.size() != 1 ||
        read.Rows.front().front() != committed_.at(*key)) {
      Violation("a point read returns the row as committed",
                std::format("{} {}\ngot {}", Spelled(key->first), key->second,
                            Literal(read.Rows)));
    }
  }

  void ReadGroup() {
    const Value& group = PickGroup();
    const std::array<Value, 1> params = {group};
    const Outcome read = db_->Run(
        "SELECT grp, ord, body FROM soak WHERE grp = ?1 ORDER BY ord", params);
    Require(read, "a group read succeeds");
    RequireOwnBodies(read.Rows);
    std::vector<Row> expected;
    for (const auto& [key, body] : committed_) {
      if (key.first == group) {
        expected.push_back({key.first, Value{key.second}, body});
      }
    }

    if (read.Rows != expected) {
      Violation("a group read returns the group as committed",
                std::format("{}: {} rows, expected {}", Spelled(group),
                            read.Rows.size(), expected.size()));
    }
  }

  void ReadAll() {
    const Outcome read = db_->Run("SELECT grp, ord, body FROM soak");
    Require(read, "a full read succeeds");
    RequireOwnBodies(read.Rows);
    std::size_t mine = 0;
    for (const Row& row : read.Rows) {
      const Key key{row.at(0), std::get<std::int64_t>(row.at(1))};
      if (!std::ranges::contains(groups_, key.first)) {
        continue;
      }

      ++mine;
      const auto expected = committed_.find(key);
      if (expected == committed_.end() || expected->second != row.at(2)) {
        Violation("a full read returns this worker's rows as committed",
                  Literal(std::span{&row, 1}));
      }
    }

    if (mine != committed_.size()) {
      Violation("a full read returns every row this worker committed",
                std::format("{} of {}", mine, committed_.size()));
    }
  }

  void Service() {
    const Outcome service = db_->Run(
        std::format("SELECT smolqlite_service({})", kServiceTimeoutMs));
    if (!service.Ok() && !IsBusy(service)) {
      Violation("a service pass succeeds", service.Message);
    }
  }

  void Checkpoint() {
    const bool truncate = std::uniform_int_distribution{0, 3}(rng_) == 0;
    const Outcome checkpoint = db_->Run(
        truncate ? "PRAGMA wal_checkpoint(TRUNCATE)" : "PRAGMA wal_checkpoint");
    if (!checkpoint.Ok() && !IsBusy(checkpoint)) {
      Violation("a checkpoint succeeds", checkpoint.Message);
    }
  }

  const Settings* settings_;
  std::mt19937_64 rng_;
  std::unique_ptr<Connection> db_;
  std::vector<Value> groups_;
  std::map<std::string, std::int64_t> next_ord_;
  std::uint64_t version_ = 0;
  std::uint64_t steps_ = 0;
  Rows committed_;
};

/// Hold read transactions open across other threads' writes and packs, and
/// require each to read the same rows twice.
void Observe(const Settings& settings,
             std::chrono::steady_clock::time_point deadline,
             std::atomic<std::uint64_t>& snapshots) {
  const auto db = Open(settings);
  while (std::chrono::steady_clock::now() < deadline) {
    Require(db->Run("BEGIN"), "a read transaction begins");
    const Outcome first =
        db->Run("SELECT grp, ord, body FROM soak ORDER BY grp, ord");
    Require(first, "a snapshot read succeeds");
    RequireOwnBodies(first.Rows);
    const Outcome again =
        db->Run("SELECT grp, ord, body FROM soak ORDER BY grp, ord");
    Require(again, "a second snapshot read succeeds");
    if (again.Rows != first.Rows) {
      Violation("a read transaction reads the same rows twice",
                std::format("{} rows, then {}", first.Rows.size(),
                            again.Rows.size()));
    }

    Require(db->Run("COMMIT"), "a read transaction ends");
    ++snapshots;
  }
}

void Verify(const Connection& db,
            std::span<const std::unique_ptr<Worker>> workers) {
  Rows expected;
  for (const auto& worker : workers) {
    expected.insert(worker->Expected().begin(), worker->Expected().end());
  }

  const Outcome read =
      db.Run("SELECT grp, ord, body FROM soak ORDER BY grp, ord");
  Require(read, "the final read succeeds");
  RequireOwnBodies(read.Rows);
  std::vector<Row> rows;
  for (const auto& [key, body] : expected) {
    rows.push_back({key.first, Value{key.second}, body});
  }

  if (read.Rows != rows) {
    Violation(
        "the table ends with every committed row",
        std::format("{} rows, expected {}", read.Rows.size(), rows.size()));
  }

  const Outcome integrity = db.Run("PRAGMA integrity_check");
  Require(integrity, "an integrity check runs");
  if (integrity.Rows != std::vector<Row>{{Text{"ok"}}}) {
    Violation("the database passes an integrity check",
              Literal(integrity.Rows));
  }
}

[[nodiscard]] auto Parse(std::span<char*> arguments) -> Settings {
  Settings settings;
  const auto number = [&](std::size_t index, auto& into) -> void {
    if (index >= arguments.size()) {
      return;
    }

    const std::string_view text = arguments[index];
    if (std::from_chars(std::to_address(text.begin()),
                        std::to_address(text.end()), into)
            .ec != std::errc{}) {
      Violation("arguments are [seconds] [workers] [seed]", text);
    }
  };

  std::int64_t seconds = settings.Duration.count();
  number(1, seconds);
  number(2, settings.Workers);
  number(3, settings.Seed);
  settings.Duration = std::chrono::seconds{seconds};
  settings.Directory =
      std::filesystem::temp_directory_path() /
      std::format("smolqlite-soak-{}-{}", settings.Seed,
                  std::chrono::steady_clock::now().time_since_epoch().count());
  return settings;
}

[[nodiscard]] auto Soak(int argc, char** argv) -> int {
  const Settings settings =
      Parse(std::span{argv, static_cast<std::size_t>(argc)});
  std::filesystem::create_directories(settings.Directory);
  std::println("soak: {} s, {} workers, seed {}, in {}",
               settings.Duration.count(), settings.Workers, settings.Seed,
               Utf8(settings.Directory));

  smolqlite::fuzz::RegisterExtension();
  {
    const auto db = Open(settings);
    db->Exec(
        "PRAGMA journal_mode = WAL; CREATE TABLE soak(grp NOT NULL, ord "
        "INTEGER NOT NULL, body, UNIQUE(grp, ord))");
    const std::array<Value, 1> options = {Text{std::string{kOptions}}};
    Require(db->Run("SELECT smolqlite_column('soak', 'body', ?1)", options),
            "the table merges");
  }

  std::vector<std::unique_ptr<Worker>> workers;
  workers.reserve(static_cast<std::size_t>(settings.Workers));
  for (int index = 0; index < settings.Workers; ++index) {
    workers.push_back(std::make_unique<Worker>(settings, index));
  }

  const auto deadline = std::chrono::steady_clock::now() + settings.Duration;
  std::atomic<std::uint64_t> snapshots = 0;
  {
    std::vector<std::jthread> threads;
    threads.reserve(workers.size() + 1);
    for (const auto& worker : workers) {
      threads.emplace_back(
          [&worker, deadline] -> void { worker->Run(deadline); });
    }

    threads.emplace_back(
        [&] -> void { Observe(settings, deadline, snapshots); });
  }

  auto db = Open(settings);
  Verify(*db, workers);
  Require(db->Run("SELECT smolqlite_service(10000)"), "a last service runs");
  Verify(*db, workers);

  const Outcome packed =
      db->Run("SELECT count(*) FROM soak WHERE body_inline IS x''");
  Require(packed, "packed rows count");
  std::uint64_t steps = 0;
  for (const auto& worker : workers) {
    steps += worker->Steps();
  }

  std::println("soak: {} steps, {} snapshots, {} packed rows", steps,
               snapshots.load(),
               std::get<std::int64_t>(packed.Rows.at(0).at(0)));
  db.reset();
  workers.clear();
  std::filesystem::remove_all(settings.Directory);
  return 0;
}

}  // namespace

/// Write, pack and read one merged table from several threads for a while,
/// then check that every committed row reads back.
auto main(int argc, char** argv) -> int {
  try {
    return Soak(argc, argv);
  } catch (const std::exception& err) {
    std::fputs(err.what(), stderr);
    std::fputc('\n', stderr);
    return 1;
  }
}
