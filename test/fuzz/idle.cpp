#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "fuzz/clock.hpp"
#include "fuzz/connection.hpp"
#include "fuzz/memfs.hpp"

using smolqlite::fuzz::Connection;
using smolqlite::fuzz::Literal;
using smolqlite::fuzz::Memfs;
using smolqlite::fuzz::Outcome;
using smolqlite::fuzz::Row;
using smolqlite::fuzz::StoppedClock;
using smolqlite::fuzz::Text;
using smolqlite::fuzz::Value;
using smolqlite::fuzz::Violation;

namespace {

using std::chrono::milliseconds;

constexpr const char* kPath = "idle.db";
constexpr int kMaxSteps = 64;
constexpr int kGroups = 3;
constexpr milliseconds kTick = std::chrono::minutes{10};
constexpr std::array<milliseconds, 2> kIdle = {
    std::chrono::hours{1},
    std::chrono::hours{4},
};

struct Item {
  std::int64_t Group;
  std::int64_t Order;
  std::string Body;
  milliseconds Written;
};

/// The rows by counter, and the last order and sequence number handed out.
struct State {
  std::map<std::int64_t, Item> Rows;
  std::int64_t LastOrder = 0;
  std::int64_t LastSequence = 0;
};

struct Chunk {
  std::int64_t Group;
  std::int64_t Tier;

  [[nodiscard]] friend auto operator<=>(const Chunk&, const Chunk&) = default;
};

/// What smolqlite packed so far.
struct Packed {
  std::set<std::int64_t> Rows;
  std::set<Chunk> Chunks;
};

enum class Layout : std::uint8_t {
  kRowid,
  kRowidAlias,
  kAutoincrement,
  kSequence,
};

/// Writes rows at known times, and requires a pass to pack a group only once
/// every row in it is old enough.
class Table final {
 public:
  explicit Table(FuzzedDataProvider& fdp)
      : fdp_(fdp),
        layout_(fdp.PickValueInArray({
            Layout::kRowid,
            Layout::kRowidAlias,
            Layout::kAutoincrement,
            Layout::kSequence,
        })),
        tiers_(fdp.ConsumeIntegralInRange<std::size_t>(1, kIdle.size())) {
    Open();
    db_->Exec(CreateSql());
    if (fdp_.ConsumeBool()) {
      Insert();
    }

    Merge();
  }

  void Step() {
    enum class Kind : std::uint8_t {
      kInsert,
      kDeleteNewest,
      kDeleteAny,
      kDeleteAll,
      kReplaceNewest,
      kReplaceOrder,
      kUpdate,
      kAdvance,
      kService,
      kBegin,
      kEnd,
      kReopen,
    };
    constexpr std::array kKinds = {
        Kind::kInsert,    Kind::kDeleteNewest,  Kind::kDeleteAny,
        Kind::kDeleteAll, Kind::kReplaceNewest, Kind::kReplaceOrder,
        Kind::kUpdate,    Kind::kAdvance,       Kind::kService,
        Kind::kBegin,     Kind::kEnd,           Kind::kReopen,
    };
    switch (fdp_.PickValueInArray(kKinds)) {
      case Kind::kInsert:
        Insert();
        break;
      case Kind::kDeleteNewest:
        DeleteNewest();
        break;
      case Kind::kDeleteAny:
        DeleteAny();
        break;
      case Kind::kDeleteAll:
        DeleteAll();
        break;
      case Kind::kReplaceNewest:
        ReplaceNewest();
        break;
      case Kind::kReplaceOrder:
        ReplaceOrder();
        break;
      case Kind::kUpdate:
        Update();
        break;
      case Kind::kAdvance:
        Advance();
        break;
      case Kind::kService:
        Service();
        break;
      case Kind::kBegin:
        Begin();
        break;
      case Kind::kEnd:
        End();
        break;
      case Kind::kReopen:
        Reopen();
        break;
    }
  }

  /// Leave the table alone until every tier is due, then require all of it to
  /// be packed.
  void Finish() {
    if (before_) {
      End();
    }

    // The first pass records the newest counter, the second one finds it old
    // enough, and the third one packs the rows that a chunk was in the way of.
    constexpr int kPasses = 3;
    for (int pass = 0; pass < kPasses; ++pass) {
      Service();
      clock_.Advance(kIdle.back());
    }

    const auto loose = Query(
        "SELECT grp, ord FROM items WHERE body_inline IS NOT x'' AND NOT "
        "EXISTS (SELECT 1 FROM _smolqlite_1_chunks AS chunk WHERE chunk.grp = "
        "items.grp AND items.ord BETWEEN first_ord AND last_ord)");
    if (!loose.empty()) {
      Violation("an idle row packs", Literal(loose));
    }

    if (const auto dead = Query("SELECT * FROM _smolqlite_1_dead");
        !dead.empty()) {
      Violation("an idle table keeps no dead row", Literal(dead));
    }

    // TODO(#130): check an empty table too once smolqlite reclaims the
    // rows that REPLACE deletes. They stay in their chunk, and no pass visits
    // the chunks of an empty table that has no dead rows.
    const auto early = Query(std::format(
        "SELECT grp, tier FROM _smolqlite_1_chunks WHERE tier <> {} AND EXISTS "
        "(SELECT 1 FROM items)",
        tiers_ - 1));
    if (!early.empty()) {
      Violation("an idle chunk reaches the last tier", Literal(early));
    }

    const std::string chunks =
        "SELECT id, grp, tier FROM _smolqlite_1_chunks ORDER BY id";
    const auto settled = Query(chunks);
    clock_.Advance(kIdle.back());
    Service();
    if (Query(chunks) != settled) {
      Violation("a pass over an idle table rewrites nothing", Literal(settled));
    }
  }

 private:
  [[nodiscard]] auto HasRowidCounter() const -> bool {
    return layout_ != Layout::kSequence;
  }

  [[nodiscard]] auto CounterColumn() const -> std::string_view {
    return layout_ == Layout::kRowid ? "rowid" : "seq";
  }

  [[nodiscard]] auto CreateSql() const -> std::string {
    const auto [column, suffix] =
        [this] -> std::pair<std::string_view, std::string_view> {
      switch (layout_) {
        case Layout::kRowid:
          return {"", ""};
        case Layout::kRowidAlias:
          return {"seq INTEGER PRIMARY KEY, ", ""};
        case Layout::kAutoincrement:
          return {"seq INTEGER PRIMARY KEY AUTOINCREMENT, ", ""};
        case Layout::kSequence:
          return {"seq INTEGER NOT NULL, ", ""};
      }
    }();
    return std::format(
        "CREATE TABLE items({}grp INTEGER NOT NULL, ord INTEGER NOT NULL, "
        "body TEXT NOT NULL, UNIQUE(grp, ord)){}",
        column, suffix);
  }

  void Merge() {
    std::string tiers;
    for (std::size_t tier = 0; tier < tiers_; ++tier) {
      std::format_to(
          std::back_inserter(tiers),
          R"({}{{"idle_time_ms": {}, "chunk_size_bytes": 4096, "level": 3}})",
          tier == 0 ? "" : ", ", kIdle.at(tier).count());
    }

    db_->Exec(std::format(
        "SELECT smolqlite_column('items', 'body', '{{\"group\": \"grp\", "
        "\"order\": \"ord\", \"counter\": \"{}\", \"tiers\": [{}]}}')",
        CounterColumn(), tiers));
    merged_ = true;
  }

  void Open() { db_ = std::make_unique<Connection>(kPath, Memfs::kName); }

  void Reopen() {
    if (before_) {
      return;
    }

    db_.reset();
    Open();
  }

  [[nodiscard]] auto Query(std::string_view sql) const -> std::vector<Row> {
    Outcome outcome = db_->Run(sql);
    if (!outcome.Ok()) {
      Violation("a harness query succeeds",
                std::format("{}\n{}", sql, outcome.Message));
    }

    return std::move(outcome.Rows);
  }

  void Write(std::string_view sql) const {
    static_cast<void>(Query(sql));
    Check();
  }

  [[nodiscard]] static auto Body(std::int64_t group, std::int64_t order)
      -> std::string {
    constexpr int kLines = 8;
    std::string body;
    for (int line = 0; line < kLines; ++line) {
      std::format_to(std::back_inserter(body), "group {} order {} says hi; ",
                     group, order);
    }

    return body;
  }

  [[nodiscard]] auto PickGroup() -> std::int64_t {
    return fdp_.ConsumeIntegralInRange<std::int64_t>(0, kGroups - 1);
  }

  /// Insert one row, and learn which rowid sqlite gave it.
  void InsertRow(std::string_view verb, std::int64_t group, std::int64_t order,
                 std::optional<std::int64_t> counter) {
    const std::string body = Body(group, order);
    const std::string_view column = merged_ ? "body_inline" : "body";
    if (!HasRowidCounter()) {
      counter = ++state_.LastSequence;
    }

    const std::string sql =
        counter
            ? std::format(
                  "{} INTO items({}, grp, ord, {}) VALUES ({}, {}, "
                  "{}, '{}')",
                  verb, CounterColumn(), column, *counter, group, order, body)
            : std::format(
                  "{} INTO items(grp, ord, {}) VALUES ({}, {}, "
                  "'{}')",
                  verb, column, group, order, body);
    static_cast<void>(Query(sql));
    if (!counter) {
      counter = std::get<std::int64_t>(
          Query("SELECT last_insert_rowid()").at(0).at(0));
    }

    std::erase_if(state_.Rows, [&](const auto& row) -> bool {
      return row.second.Group == group && row.second.Order == order;
    });
    packed_.Rows.erase(*counter);
    state_.Rows.insert_or_assign(*counter, Item{
                                               .Group = group,
                                               .Order = order,
                                               .Body = body,
                                               .Written = clock_.Now(),
                                           });
  }

  void Insert() {
    constexpr int kMaxRows = 4;
    const auto group = PickGroup();
    const auto count = fdp_.ConsumeIntegralInRange(1, kMaxRows);
    for (int row = 0; row < count; ++row) {
      InsertRow("INSERT", group, ++state_.LastOrder, std::nullopt);
    }

    Check();
  }

  void DeleteNewest() {
    constexpr std::size_t kMaxRows = 4;
    const auto count = fdp_.ConsumeIntegralInRange<std::size_t>(1, kMaxRows);
    if (state_.Rows.empty()) {
      return;
    }

    const auto first = std::ranges::prev(
        state_.Rows.end(),
        static_cast<std::ptrdiff_t>(std::min(count, state_.Rows.size())));
    const auto counter = first->first;
    state_.Rows.erase(first, state_.Rows.end());
    Write(std::format("DELETE FROM items WHERE {} >= {}", CounterColumn(),
                      counter));
  }

  [[nodiscard]] auto PickRow() -> std::map<std::int64_t, Item>::iterator {
    return std::ranges::next(
        state_.Rows.begin(),
        static_cast<std::ptrdiff_t>(fdp_.ConsumeIntegralInRange<std::size_t>(
            0, state_.Rows.size() - 1)));
  }

  void DeleteAny() {
    if (state_.Rows.empty()) {
      return;
    }

    const auto row = PickRow();
    const auto counter = row->first;
    state_.Rows.erase(row);
    Write(std::format("DELETE FROM items WHERE {} = {}", CounterColumn(),
                      counter));
  }

  void DeleteAll() {
    state_.Rows.clear();
    Write("DELETE FROM items");
  }

  /// REPLACE deletes the old row without firing its triggers.
  void ReplaceNewest() {
    if (state_.Rows.empty()) {
      return;
    }

    const auto newest = std::ranges::prev(state_.Rows.end());
    const auto counter = newest->first;
    const auto group = fdp_.ConsumeBool() ? newest->second.Group : PickGroup();
    state_.Rows.erase(newest);
    InsertRow("INSERT OR REPLACE", group, ++state_.LastOrder,
              HasRowidCounter() ? std::optional{counter} : std::nullopt);
    if (!HasRowidCounter()) {
      static_cast<void>(
          Query(std::format("DELETE FROM items WHERE seq = {}", counter)));
    }

    Check();
  }

  void ReplaceOrder() {
    if (state_.Rows.empty()) {
      return;
    }

    const auto row = PickRow();
    // TODO(#129): replace this row too once smolqlite notices it. The
    // conflict deletes the row that the newest checkpoint points at without
    // firing the delete trigger, so new rows can take counters that the
    // checkpoint covers, and those rows pack at once.
    const auto newest = Query(
        "SELECT counter FROM _smolqlite_1_checkpoints ORDER BY time_ms DESC, "
        "rowid DESC LIMIT 1");
    if (!newest.empty() && newest.at(0).at(0) == Value{row->first}) {
      return;
    }

    const auto [group, order] = std::pair{row->second.Group, row->second.Order};
    InsertRow("INSERT OR REPLACE", group, order, std::nullopt);
    Check();
  }

  void Update() {
    if (state_.Rows.empty()) {
      return;
    }

    const auto row = PickRow();
    row->second.Body += "edited; ";
    Write(
        std::format("UPDATE items SET body_inline = body || 'edited; ' WHERE "
                    "{} = {}",
                    CounterColumn(), row->first));
  }

  void Advance() {
    constexpr int kMaxTicks = 30;
    clock_.Advance(kTick * fdp_.ConsumeIntegralInRange(1, kMaxTicks));
  }

  void Begin() {
    if (before_) {
      return;
    }

    static_cast<void>(Query("BEGIN"));
    before_ = std::pair{state_, packed_};
  }

  void End() {
    if (!before_) {
      return;
    }

    const bool commits = fdp_.ConsumeBool();
    static_cast<void>(Query(commits ? "COMMIT" : "ROLLBACK"));
    if (!commits) {
      std::tie(state_, packed_) = *std::move(before_);
    }

    before_.reset();
    Check();
  }

  [[nodiscard]] auto Age(std::int64_t group) const -> milliseconds {
    milliseconds youngest = milliseconds::max();
    for (const auto& [counter, item] : state_.Rows) {
      if (item.Group == group) {
        youngest = std::min(youngest, clock_.Now() - item.Written);
      }
    }

    return youngest;
  }

  void Service() {
    static_cast<void>(Query("SELECT smolqlite_service(60000)"));
    Packed packed;
    for (const Row& row :
         Query(std::format("SELECT {} FROM items WHERE body_inline IS x''",
                           CounterColumn()))) {
      packed.Rows.insert(std::get<std::int64_t>(row.at(0)));
    }

    for (const Row& row :
         Query("SELECT DISTINCT grp, tier FROM _smolqlite_1_chunks")) {
      packed.Chunks.insert({
          .Group = std::get<std::int64_t>(row.at(0)),
          .Tier = std::get<std::int64_t>(row.at(1)),
      });
    }

    for (const auto counter : packed.Rows) {
      const auto group = state_.Rows.at(counter).Group;
      if (!packed_.Rows.contains(counter) && Age(group) < kIdle.front()) {
        Violation("a row packs only once its group is idle",
                  std::format("row {} of group {}, last written {} ago",
                              counter, group, Age(group)));
      }
    }

    for (const auto& chunk : packed.Chunks) {
      const auto idle = kIdle.at(static_cast<std::size_t>(chunk.Tier));
      if (!packed_.Chunks.contains(chunk) && Age(chunk.Group) < idle) {
        Violation("a chunk is promoted only once its group is idle",
                  std::format("group {} in tier {}, last written {} ago",
                              chunk.Group, chunk.Tier, Age(chunk.Group)));
      }
    }

    packed_ = std::move(packed);
    Check();
  }

  void Check() const {
    std::vector<Row> expected;
    expected.reserve(state_.Rows.size());
    for (const auto& [counter, item] : state_.Rows) {
      expected.push_back({
          Value{counter},
          Value{item.Group},
          Value{item.Order},
          Text{item.Body},
      });
    }

    const auto rows = Query(std::format(
        "SELECT {0}, grp, ord, body FROM items ORDER BY {0}", CounterColumn()));
    if (rows != expected) {
      Violation(
          "the table holds what was written",
          std::format("{}\nexpected\n{}", Literal(rows), Literal(expected)));
    }
  }

  FuzzedDataProvider& fdp_;
  StoppedClock clock_;
  Layout layout_;
  std::size_t tiers_;
  std::unique_ptr<Connection> db_;
  bool merged_ = false;
  State state_;
  Packed packed_;
  std::optional<std::pair<State, Packed>> before_;
};

}  // namespace

extern "C" auto LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) -> int {
  smolqlite::fuzz::RegisterExtension();
  return 0;
}

/// Let time pass between writes, deletes and passes, and check that only idle
/// rows pack.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                       std::size_t size) -> int {
  FuzzedDataProvider fdp{data, size};
  const Memfs memfs{fdp.ConsumeIntegral<std::uint64_t>()};
  Table table{fdp};
  for (int step = 0; step < kMaxSteps && fdp.remaining_bytes() > 0; ++step) {
    table.Step();
  }

  table.Finish();
  return 0;
}
