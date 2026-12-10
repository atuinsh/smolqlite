/// A merged column reads like a plain one while `smolqlite_service` moves its
/// rows from `<col>_inline` into chunks.
///
/// An app action is what a statement does to one row, triggers included, so a
/// statement can be several actions, or none if it is refused. A service action
/// is one transaction, and the service must pick its rows inside it. SQLite has
/// one writer, commits atomically and isolates connections, so nobody sees half
/// an action, and a ROLLBACK or a crash only returns to an earlier state.
///
/// The app must:
///   - leave the `_smolqlite_*` tables and triggers alone
///   - keep triggers enabled on every connection that writes
///   - keep (group, order) unique, and never make `<col>_inline` unique
///   - finish its SELECTs before it calls the service on the same connection,
///     since one that saw x'' may look for a copy that the service reclaimed
///
/// Run the scenarios, then check every state that a small table can reach:
///   quint test smolqlite_test.qnt
///   quint verify smolqlite_test.qnt --backend tlc --search-observations
module smolqlite {
  /// A row's (group, order).
  ///
  /// Groups compare as BINARY, in the service's queries too, whatever the
  /// collation of their column. Orders are integers. Neither is ever NULL.
  type Key = (str, int)

  /// What the app can store. x'' is not a value: it marks a packed row.
  ///
  /// `Unpackable` is NULL, a number, or anything too big for a chunk.
  type Value = Content(str) | Unpackable

  /// What `<col>_inline` holds. `Packed` is x''.
  type Cell = Inline(Value) | Packed

  /// The decoded content of rows from one group. A damaged chunk is an error.
  type Chunk = Key -> str

  /// Ghost state is only for the invariants: smolqlite does not store it.
  type Db = {
    cells: Key -> Cell,
    chunks: Set[Chunk],
    // Hints from the triggers: keys with a stale copy, one that no row reads.
    // `_dead` can list a key twice, so clearing a key deletes all its entries.
    dead: Set[Key],
    // Ghost: stale keys missing from `dead`, since OR REPLACE fires no trigger.
    // TODO(markovejnovic): decide how the service finds these. Until then,
    // replaced bytes can stay on disk. Checking chunks against the table now
    // and then catches every case. An insert trigger is cheaper, but misses
    // conflicts on other unique columns.
    replaced: Set[Key],
    // Ghost: an index on the merged column. SQLite sets a row's entry when it
    // writes the row, by reading the column.
    index: Key -> Set[Value],
  }

  const KEYS: Set[Key]
  const CONTENTS: Set[str]

  var db: Db
  /// Ghost: what a plain column would hold.
  var truth: Key -> Value

  pure def without(m: Key -> a, ks: Set[Key]): Key -> a =
    m.keys().exclude(ks).mapBy(k => m.get(k))

  pure def allRows(chunks: Set[Chunk]): Chunk =
    chunks.map(c => c.keys().map(k => (k, c.get(k)))).flatten().setToMap()

  /// False for no rows at all: a chunk is never empty.
  pure def inOneGroup(c: Chunk): bool =
    c.keys().map(((grp, _)) => grp).size() == 1

  pure def hasRow(d: Db, k: Key): bool = d.cells.keys().contains(k)

  pure def isPacked(d: Db, k: Key): bool =
    d.hasRow(k) and d.cells.get(k) == Packed

  pure def staleKeys(d: Db): Set[Key] =
    d.chunks.allRows().keys().filter(k => not(d.isPacked(k)))

  /// Every value the merged column can return, whichever chunk is tried first.
  ///
  /// TODO(claude-code): implementation differs from spec: it uses the chunks in
  /// `main`, even if the table is in an attached database.
  pure def read(d: Db, k: Key): Set[Value] =
    match d.cells.get(k) {
      | Inline(v) => Set(v)
      | Packed =>
          d.chunks.filter(c => c.keys().contains(k)).map(c => Content(c.get(k)))
    }

  pure def writeRow(d: Db, k: Key, cell: Cell): Db = {
    val written = { ...d, cells: d.cells.put(k, cell) }
    { ...written, index: d.index.put(k, written.read(k)) }
  }

  pure def removeRow(d: Db, k: Key): Db =
    { ...d, cells: d.cells.without(Set(k)), index: d.index.without(Set(k)) }

  /// The `_delete` and `_update` triggers.
  pure def hintIfPacked(d: Db, k: Key): Db =
    if (d.isPacked(k)) { ...d, dead: d.dead.union(Set(k)) } else d

  pure def dropCopies(d: Db, ks: Set[Key]): Db = {
    ...d,
    chunks: d.chunks.map(c => c.without(ks)).filter(c => c.keys() != Set()),
    dead: d.dead.exclude(ks),
    replaced: d.replaced.exclude(ks),
  }

  pure def insertChunk(d: Db, c: Chunk): Db =
    if (c.keys() == Set()) d else { ...d, chunks: d.chunks.union(Set(c)) }

  pure def markPacked(d: Db, ks: Set[Key]): Db =
    ks.fold(d, (acc, k) => acc.writeRow(k, Packed))

  /// `smolqlite_column` on an empty table. One with rows is some inserts away.
  ///
  /// TODO(claude-code): implementation differs from spec: it accepts a table
  /// that already holds x'', and takes that row for a packed one. It also
  /// accepts a column declared UNIQUE or REFERENCES, which x'' can violate:
  /// `pack` then fails, or deletes rows under ON CONFLICT REPLACE.
  action init = all {
    db' = {
      cells: Map(),
      chunks: Set(),
      dead: Set(),
      replaced: Set(),
      index: Map(),
    },
    truth' = Map(),
  }

  /// INSERT of a new row. Refuses x'', which is not a `Value`.
  ///
  /// TODO(claude-code): implementation differs from spec: it accepts x'', and
  /// the row then reads any stale copy at its key. It also fails on a NULL key,
  /// where OR IGNORE should skip the row and OR REPLACE use the default.
  action insert(k: Key, v: Value): bool = all {
    not(db.hasRow(k)),
    db' = db.writeRow(k, Inline(v)),
    truth' = truth.put(k, v),
  }

  /// UPDATE of `<col>_inline`, also through an upsert.
  ///
  /// The app must not set x'', which SQLite cannot tell from the service doing
  /// so. The row would lose its content or read a stale copy, and `dead` could
  /// name a key that no chunk has. The service must just delete such a hint.
  ///
  /// TODO(claude-code): implementation differs from spec: for a BEFORE UPDATE
  /// trigger, SQLite loads only the columns that it names or the UPDATE sets.
  /// Without the group and order, any UPDATE fails, even of another column.
  /// Without `<col>_inline`, NEW.<col> is NULL. `rekey` also fails if a second
  /// merged column has another group or order.
  action update(k: Key, v: Value): bool = all {
    db.hasRow(k),
    db' = db.hintIfPacked(k).writeRow(k, Inline(v)),
    truth' = truth.put(k, v),
  }

  /// UPDATE of the group or order. Refuses a packed row.
  ///
  /// The chunk has the row's content under its old key.
  ///
  /// TODO(claude-code): implementation differs from spec: if the group or order
  /// is the INTEGER PRIMARY KEY, UPDATE of rowid, _rowid_ or oid rekeys even a
  /// packed row, which loses its content. It also fails on a NULL key, where OR
  /// IGNORE should skip the row and OR REPLACE use the default.
  action rekey(k: Key, dest: Key): bool = all {
    db.hasRow(k),
    not(db.isPacked(k)),
    not(db.hasRow(dest)),
    db' = db.removeRow(k).writeRow(dest, db.cells.get(k)),
    truth' = truth.without(Set(k)).put(dest, truth.get(k)),
  }

  action delete(k: Key): bool = all {
    db.hasRow(k),
    db' = db.hintIfPacked(k).removeRow(k),
    truth' = truth.without(Set(k)),
  }

  /// What OR REPLACE does to each row in conflict, before the write itself.
  ///
  /// The conflict can be on the key or on any other unique column. With `PRAGMA
  /// recursive_triggers` on, this is a `delete` instead.
  action evict(k: Key): bool = all {
    db.hasRow(k),
    db' = {
      ...db.removeRow(k),
      replaced: db.replaced.union(if (db.isPacked(k)) Set(k) else Set()),
    },
    truth' = truth.without(Set(k)),
  }

  /// The service moves inline rows of one group into a new chunk.
  ///
  /// It may pick any rows, so idle times, sizes and tiers cannot break a read.
  /// The app's triggers must let its UPDATE to x'' through, and must not answer
  /// it by deleting a row being packed or writing its key or `<col>_inline`.
  ///
  /// TODO(claude-code): implementation differs from spec: `smolqlite_service`
  /// neither packs nor rewrites.
  action pack(rows: Chunk): bool = all {
    rows.inOneGroup(),
    rows.keys().subseteq(db.cells.keys()),
    rows.keys().forall(k => db.cells.get(k) == Inline(Content(rows.get(k)))),
    // In this order: writing x'' reads the row for the index, so by then its
    // content must be in the new chunk and in no other.
    db' = db.dropCopies(rows.keys()).insertChunk(rows).markPacked(rows.keys()),
    truth' = truth,
  }

  pure def joinChunks(d: Db, old: Set[Chunk]): Db = {
    val rows = old.allRows()
    // Ask the table what is stale: `dead` misses what OR REPLACE left.
    d.dropCopies(rows.keys()).insertChunk(rows.without(d.staleKeys()))
  }

  /// The service joins chunks of one group and reclaims their stale copies.
  ///
  /// Compacting chunks and moving them up a tier are both this.
  action rewrite(old: Set[Chunk]): bool = all {
    old.subseteq(db.chunks),
    old.allRows().inOneGroup(),
    db' = db.joinChunks(old),
    truth' = truth,
  }

  pure val VALUES = CONTENTS.map(c => Content(c)).union(Set(Unpackable))
  pure val CHUNKS = KEYS.powerset().map(ks => ks.setOfMaps(CONTENTS)).flatten()

  action step = any {
    { nondet k = KEYS.oneOf(); nondet v = VALUES.oneOf(); insert(k, v) },
    { nondet k = KEYS.oneOf(); nondet v = VALUES.oneOf(); update(k, v) },
    { nondet k = KEYS.oneOf(); nondet dest = KEYS.oneOf(); rekey(k, dest) },
    { nondet k = KEYS.oneOf(); delete(k) },
    { nondet k = KEYS.oneOf(); evict(k) },
    { nondet rows = CHUNKS.oneOf(); pack(rows) },
    { nondet old = db.chunks.powerset().oneOf(); rewrite(old) },
  }

  val plainReads = truth.keys().mapBy(k => Set(truth.get(k)))

  /// The promise: the merged column reads like a plain one.
  invariant readsMatchTruth =
    db.cells.keys().mapBy(k => db.read(k)) == plainReads

  invariant indexMatchesTruth = db.index == plainReads

  invariant chunksHoldOneGroup = db.chunks.forall(c => c.inOneGroup())

  invariant keysAreInOneChunk =
    KEYS.forall(k => db.chunks.filter(c => c.keys().contains(k)).size() <= 1)

  /// Only OR REPLACE leaves a stale copy unhinted. Every hint has a stale copy.
  invariant hintsMatchStaleCopies = db.staleKeys() == db.dead.union(db.replaced)

  /// A rewrite reclaims every stale copy it meets, hinted or not.
  invariant rewritesReclaimStaleCopies = db.chunks.forall(c =>
    db.joinChunks(Set(c)).staleKeys() == db.staleKeys().exclude(c.keys())
  )

  /// A key came back while a chunk still has its old copy.
  observation staleCopyOfInlineRow = db.staleKeys().exists(k => db.hasRow(k))

  /// A rewrite has something to keep and something to reclaim.
  observation partlyStaleChunk = db.chunks.exists(c => and {
    c.keys().exists(k => db.isPacked(k)),
    c.keys().exists(k => not(db.isPacked(k))),
  })

  observation unhintedStaleCopy = db.replaced != Set()
}
