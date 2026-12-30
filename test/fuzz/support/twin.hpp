#ifndef SMOLQLITE_FUZZ_TWIN_HPP
#define SMOLQLITE_FUZZ_TWIN_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fuzz/connection.hpp"

class FuzzedDataProvider;

namespace smolqlite::fuzz {

/// Whether `Schema::Generate` may add what `smolqlite_column` should refuse.
enum class Hazards : std::uint8_t { kNone, kAllowed };

/// Whether `Schema::Generate` may pick settings that give up atomic commits.
enum class Journal : std::uint8_t { kAny, kDurable };

/// A column whose values the twins compare.
struct BodyColumn {
  std::string Name;
  std::string Declaration;
  bool Merged;
  /// Whether the column aliases the rowid, which sqlite fills at random when
  /// a row leaves it NULL and the largest rowid is taken.
  bool RowidAlias;
};

/// A table layout, its smolqlite options, and the database settings around it.
struct Schema {  // NOLINT(clang-analyzer-optin.performance.Padding)
  enum class Layout : std::uint8_t { kRowid, kOrderIsRowid, kWithoutRowid };

  Hazards Risk;
  std::string Table;
  Layout Shape;
  bool Strict;
  std::string Group;
  std::string GroupType;
  bool GroupNotNull;
  std::string Order;
  std::string OrderType;
  bool OrderNotNull;
  /// Whether a `seq` column counts writes in place of the rowid.
  bool Sequence;
  /// Whether a `u INTEGER UNIQUE` column lets `REPLACE` delete other rows.
  bool Unique;
  /// How `(group, order)` is unique: a table constraint, an index, or not.
  enum class Key : std::uint8_t { kConstraint, kIndex, kNone } KeyKind;
  std::vector<BodyColumn> Bodies;
  /// Column definitions and table constraints after the regular ones.
  std::vector<std::string> Clauses;
  /// Statements run on both tables before conversion; `{bare}` is the table.
  std::vector<std::string> Objects;
  /// The `tiers` array of the `smolqlite_column` options.
  std::string Tiers;
  /// Counter to name in the options, when it is not the default.
  std::optional<std::string> Counter;
  /// `cache_size_bytes` to name in the options, when it is not the default.
  std::optional<std::uint64_t> CacheSizeBytes;
  /// How the `smolqlite_column` call misnames what it merges, so that it must
  /// refuse.
  enum class Misnamed : std::uint8_t {
    kNone,
    kGroupIsOrder,
    kGroupIsBody,
    kNoGroup,
    kNoTable,
    kCounterIsBody,
  } Misnaming;

  std::string Encoding;
  int PageSize;
  std::string AutoVacuum;
  std::string JournalMode;
  int CacheSize;
  bool RecursiveTriggers;
  bool BodyIndex;
  bool Audit;
  /// Statements every connection runs after opening.
  std::vector<std::string> Pragmas;
  /// `SQLITE_DBCONFIG_*` options every connection sets after opening.
  std::vector<std::pair<int, bool>> DbConfigs;
  /// Whether to give each merged column a trained dictionary up front, since a
  /// fuzz input rarely stores enough for smolqlite to train its own.
  bool Dictionary;
  /// Smolqlite tables outside `main` that every connection sees, which
  /// smolqlite must never read: TEMP tables named like smolqlite's own.
  enum class Decoy : std::uint8_t { kNone, kTemp } Decoys;

  [[nodiscard]] static auto Generate(FuzzedDataProvider& fdp, Hazards risk,
                                     Journal journal) -> Schema;
};

/// What `Twin::Convert` saw `smolqlite_column` do.
enum class Conversion : std::uint8_t { kAccepted, kRefused, kInterrupted };

/// A smolqlite table and a plain table that must always read alike.
///
/// Every write runs against the smolqlite table and then, unless smolqlite
/// refused it as documented, against the plain table, and both must agree on
/// the outcome. Methods returning `bool` return `false` when a failure the
/// options tolerate interrupted them; call `Settle` before going on.
/// A read of the smolqlite table left open while other statements run.
struct OpenRead {
  /// What the rest of the read must return: the rows it began with, each once
  /// and all of them; each row's value only, once its own connection packed
  /// rows under it; or anything, once its own connection changed rows.
  enum class Promise : std::uint8_t { kSnapshot, kValues, kNothing };

  Cursor Rows;
  /// The rows the read began with, by key.
  std::map<Row, Row> Expected;
  /// The keys of the rows it returned so far.
  std::set<Row> Returned;
  Promise Held;
  /// Whether the table was merged when the read began, so the twin's checks
  /// of smolqlite's tables hold in the read's snapshot.
  bool Merged;
};

class Twin final {
 public:
  struct Options {
    /// Wrap each write in its own transaction when none is open, so a fault
    /// between the two tables' statements cannot split them.
    bool AtomicPairs = false;
    /// Record the plain table at each commit, for `Recovered`.
    bool TrackCommits = false;
    /// Rename, extend and rebuild both tables between steps. Only for
    /// harnesses without faults, since the twin cannot tell whether
    /// interrupted DDL committed.
    bool Alters = false;
    /// Report whether an injected fault or another connection caused a
    /// failure.
    std::function<bool(const Outcome&)> Tolerated = [](const Outcome&) -> bool {
      return false;
    };
  };

  Twin(FuzzedDataProvider& fdp, Schema schema, Options options);

  [[nodiscard]] auto Connect() const -> std::unique_ptr<Connection>;

  [[nodiscard]] auto Create(const Connection& db) -> bool;
  [[nodiscard]] auto Fill(const Connection& db, int rows) -> bool;
  [[nodiscard]] auto Convert(const Connection& db) -> Conversion;

  /// Run one random write, read, service, transaction or maintenance step.
  [[nodiscard]] auto Step(const Connection& db) -> bool;
  [[nodiscard]] auto Write(const Connection& db) -> bool;
  [[nodiscard]] auto Read(const Connection& db) -> bool;
  [[nodiscard]] auto Service(const Connection& db) -> bool;
  /// Let every row go idle, run service until it has nothing left to do, and
  /// require that it reclaimed every dead row, moved every chunk to the last
  /// tier, and left only rows loose that a chunk would not shrink. Only for
  /// connections without faults or open transactions.
  void Finish(const Connection& db);
  /// Write enough rows at once for smolqlite to train a dictionary.
  [[nodiscard]] auto WriteBulk(const Connection& db) -> bool;
  /// Copy the database, require the copy to hold the same rows and work, and
  /// sometimes corrupt the copy's chunks to see that reads notice.
  [[nodiscard]] auto Copy(const Connection& db) -> bool;
  /// Start a read of the smolqlite table and step its first row, so it holds
  /// the snapshot it began with; `std::nullopt` if it is already done or a
  /// tolerated fault stopped it.
  [[nodiscard]] auto BeginRead(const Connection& db) const
      -> std::optional<OpenRead>;
  /// Step up to `rows` more rows of `read`; false once it is done or a
  /// tolerated fault stopped it.
  [[nodiscard]] auto Advance(OpenRead& read, std::size_t rows) const -> bool;
  /// Move every checkpoint back in time, as if the tables sat idle that long.
  [[nodiscard]] auto Elapse(const Connection& db) const -> bool;
  [[nodiscard]] auto Elapse(const Connection& db, std::int64_t elapsedMs) const
      -> bool;

  /// Roll back whatever an interrupted step left open, then check that an
  /// interrupted conversion changed nothing.
  void Settle(const Connection& db);

  /// Forget transaction state once the connection that held it closed.
  void Forget();

  /// Compare both tables in full and check smolqlite's own tables.
  [[nodiscard]] auto Check(const Connection& db) const -> bool;

  /// Read both tables in full, which must agree.
  [[nodiscard]] auto Snapshot(const Connection& db) const
      -> std::optional<std::vector<Row>>;

  /// Check a database reopened after a crash: the plain table must hold what
  /// the last commit or the one in flight wrote, and the twins must agree.
  void Recovered(const Connection& db);

  [[nodiscard]] auto IsConverted() const noexcept -> bool { return converted_; }

 private:
  struct Names;
  struct Statement;

  // IWYU pragma: no_forward_declare smolqlite::fuzz::Twin::Interruption
  /// A `smolqlite_column` call a fault interrupted.
  struct Interruption {
    /// The body it was converting.
    std::size_t Body;
    /// The schemas it leaves behind unless it committed: the one before the
    /// call or, if a transaction around it rolled back too, the one before
    /// `Convert`.
    std::vector<std::vector<Row>> Schemas;
  };

  /// The ids of the columns that smolqlite has merged.
  [[nodiscard]] auto MergedConfigs() const -> std::vector<std::int64_t>;
  [[nodiscard]] auto StoresDictionary(const Connection& db,
                                      std::int64_t config) const
      -> std::optional<bool>;

  [[nodiscard]] auto Pair(const Connection& db, const Statement& statement)
      -> bool;
  [[nodiscard]] auto Compare(const Connection& db,
                             const Statement& statement) const -> bool;
  void Agree(const Outcome& smol, const Outcome& plain,
             const Statement& statement, std::string_view sql) const;
  [[nodiscard]] auto Control(const Connection& db) -> bool;
  [[nodiscard]] auto Maintain(const Connection& db) -> bool;
  [[nodiscard]] auto Commit(const Connection& db, std::string_view sql)
      -> std::optional<Outcome>;
  [[nodiscard]] auto Expect(const Connection& db, std::string_view sql) const
      -> bool;
  [[nodiscard]] auto ConvertEach(const Connection& db) -> Conversion;
  [[nodiscard]] auto VerifyRefusal(const Connection& db, const Outcome& outcome,
                                   const std::vector<Row>& schema,
                                   const std::vector<Row>& rows) const
      -> Conversion;
  /// The `smolqlite_column` options for merging `body`.
  [[nodiscard]] auto OptionsJson(std::string_view body) const -> std::string;
  /// Run the same schema change on both tables.
  [[nodiscard]] auto Alter(const Connection& db) -> bool;
  [[nodiscard]] auto Open(const char* path) const
      -> std::unique_ptr<Connection>;
  [[nodiscard]] auto DecoyStatements() const -> std::vector<std::string>;
  /// Copy `source` into the empty `copy` with SQL statements, smolqlite's
  /// tables first; `std::nullopt` if a tolerated fault stopped a query.
  [[nodiscard]] auto CopyByStatements(const Connection& source,
                                      const Connection& copy) const
      -> std::optional<Outcome>;
  [[nodiscard]] auto CopyRows(const Connection& source, const Connection& copy,
                              const std::string& table) const -> Outcome;
  [[nodiscard]] auto CheckCopy(const Connection& copy,
                               std::span<const Row> source) -> bool;
  /// Corrupt one of `copy`'s chunks, then read every row of `rows` from it.
  [[nodiscard]] auto Tamper(const Connection& copy,
                            std::span<const Row> rows) const -> bool;
  /// Run `statements` until one fails, returning the last outcome.
  [[nodiscard]] auto RunAll(const Connection& db,
                            std::span<const std::string> statements) const
      -> Outcome;
  /// The statements that rebuild a table the way sqlite documents for changes
  /// ALTER TABLE cannot make, recreating its indexes, triggers and every view.
  /// Leaves smolqlite's own objects out unless `keep_internal`.
  [[nodiscard]] auto Rebuild(const Connection& db, const Names& names,
                             bool keep_internal) const
      -> std::optional<std::vector<std::string>>;
  /// Corrupt or delete the dictionary that `copy`'s chunks were packed with.
  [[nodiscard]] auto TamperDictionary(const Connection& copy,
                                      std::int64_t config) const -> bool;
  /// Call smolqlite in a way it must refuse, and require nothing to change.
  [[nodiscard]] auto Misuse(const Connection& db) -> bool;
  /// Require `sql` to fail; false if the failure was a tolerated fault.
  /// Give the merged column `config` a dictionary trained at startup.
  [[nodiscard]] auto PlantDictionary(const Connection& db,
                                     std::int64_t config) const -> bool;
  /// Turn smolqlite's objects into the ones that an older release made.
  [[nodiscard]] auto Downgrade(const Connection& db) -> bool;

  /// Run passes a day apart, until a table without lost rows is settled.
  void RunIdlePasses(const Connection& db) const;

  /// Whether the merged table's rows can become idle.
  [[nodiscard]] auto Ages(const Connection& db) const -> bool;

  /// Whether a chunk still holds a row that is gone from the table.
  [[nodiscard]] auto LostRows(const Connection& db) const -> bool;
  void RequireLooseRowsStayLoose(const Connection& db, std::size_t body,
                                 std::int64_t config) const;
  [[nodiscard]] auto WhileAttached(const Connection& db,
                                   std::span<const Value> merge_call) const
      -> bool;
  [[nodiscard]] auto RefuseNewerFormat(const Connection& copy,
                                       std::int64_t config) const -> bool;
  [[nodiscard]] auto Refused(const Connection& db, std::string_view sql,
                             std::span<const Value> params = {}) const -> bool;
  [[nodiscard]] auto MergeInternal(const Connection& db) const -> bool;
  [[nodiscard]] auto WithoutTriggers(const Connection& db,
                                     std::span<const Value> merge_call) const
      -> bool;
  [[nodiscard]] auto ReadDirectly(const Connection& db) const -> bool;
  /// Require `_smolqlite_read` to keep a byte order mark that starts a value.
  [[nodiscard]] auto ReadsMarkedText(const Connection& db,
                                     const Value& config) const -> bool;
  [[nodiscard]] auto ServiceFor(const Connection& db,
                                std::int64_t timeout_ms) const -> bool;
  /// Convert inside a transaction or, with `savepoint`, a savepoint, roll it
  /// back, and require the table as it was; false if a fault interrupted it.
  [[nodiscard]] auto ConvertAndRollBack(const Connection& db, bool savepoint)
      -> bool;
  [[nodiscard]] auto CreateLateObjects(const Connection& db) -> bool;
  [[nodiscard]] auto NextInsert() -> Statement;
  [[nodiscard]] auto NextWrite() -> Statement;
  [[nodiscard]] auto NextRead() -> Statement;
  [[nodiscard]] auto Smol() const -> Names;
  [[nodiscard]] auto Plain() const -> Names;
  [[nodiscard]] auto Render(std::string_view sql, const Names& names,
                            std::size_t body) const -> std::string;
  [[nodiscard]] auto Columns() const -> std::string;
  /// The columns of `row` that identify it.
  [[nodiscard]] auto KeyOf(const Row& row) const -> Row;
  [[nodiscard]] auto Ordering() const -> std::string_view;
  [[nodiscard]] auto Dump(const Connection& db, const Names& names) const
      -> std::optional<std::vector<Row>>;
  [[nodiscard]] auto Meta(const Connection& db, std::string_view sql,
                          std::span<const Value> params = {}) const
      -> std::optional<std::vector<Row>>;
  [[nodiscard]] auto Run(const Connection& db, std::string_view sql,
                         std::span<const Value> params = {}) const -> Outcome;
  [[nodiscard]] auto CheckInternals(const Connection& db) const -> bool;
  void Resync(const Connection& db);

  FuzzedDataProvider& fdp_;
  Schema schema_;
  Options options_;
  /// Which bodies smolqlite_column converted, so writes go to their inline
  /// column.
  std::vector<bool> inline_;
  /// Each body's inline column, `<body>_inline` unless a step renamed it.
  std::vector<std::string> inline_names_;
  /// Each converted body's `_smolqlite_config` id.
  std::vector<std::optional<std::int64_t>> config_ids_;
  /// The smolqlite table's name when the twin created it.
  std::string smol_prefix_;
  std::string plain_table_;
  /// Columns `Alter` added to both tables and has not dropped yet.
  std::vector<std::string> extra_columns_;
  std::uint64_t next_name_ = 0;
  TextEncoding encoding_;
  bool converted_ = false;
  std::int64_t next_sequence_ = 1;
  std::vector<std::string> savepoints_;
  std::uint64_t next_savepoint_ = 0;
  std::vector<Row> committed_;
  std::vector<Row> pending_;
  /// The schema when `Convert` began, before any wrapping transaction.
  std::vector<Row> convert_schema_;
  /// The last `smolqlite_column` call a fault interrupted, if any.
  std::optional<Interruption> interrupted_;
};

}  // namespace smolqlite::fuzz

#endif  // SMOLQLITE_FUZZ_TWIN_HPP
