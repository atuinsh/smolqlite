<p align="center">
  <img src=".github/logo.png" width="200" alt="smolqlite logo" />
</p>

<h1 align="center">smolqlite</h1>

<p align="center">
  <a href="https://github.com/atuinsh/smolqlite/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/atuinsh/smolqlite/ci.yml?branch=main&style=flat-square&logo=githubactions&logoColor=white" /></a>
  <a href="https://codecov.io/gh/atuinsh/smolqlite"><img src="https://img.shields.io/codecov/c/github/atuinsh/smolqlite/main?style=flat-square&logo=codecov&logoColor=white" /></a>
  <a href="https://codspeed.io/atuinsh/smolqlite"><img src="https://img.shields.io/endpoint?url=https://codspeed.io/badge.json&style=flat-square" /></a>
  <a href="https://github.com/atuinsh/smolqlite/blob/main/LICENSE"><img src="https://img.shields.io/github/license/atuinsh/smolqlite?style=flat-square" /></a>
  <a href="https://discord.gg/Fq8bJSKPHh"><img src="https://img.shields.io/discord/954121165239115808?style=flat-square&label=discord&logo=discord&logoColor=white" /></a>
  <a href="https://forum.atuin.sh"><img src="https://img.shields.io/discourse/users?server=https%3A%2F%2Fforum.atuin.sh&style=flat-square&label=forum&logo=discourse&logoColor=white" /></a>
</p>

smolqlite is a SQLite extension for automatically compressing on-disk `TEXT`
and `BLOB` data.

smolqlite works by merging rows into chunks, and then compressing them with
`zstd`. smolqlite works best when you rarely update/delete rows. It is not
performant for rows you keep rewriting.

We built this for [Atuin](https://github.com/atuinsh/atuin) to make our storage
of agent transcripts smaller on user machines.

## Benchmarks

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="test/bench/chart/storage_dark.svg">
  <img alt="Database size with smolqlite and with zstd per row, relative to plain SQLite" src="test/bench/chart/storage_light.svg">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="test/bench/chart/crud_dark.svg">
  <img alt="Instructions per insert, read, update and delete with smolqlite, relative to plain SQLite" src="test/bench/chart/crud_light.svg">
</picture>

TODO(markovejnovic): add [sqlite-zstd](https://github.com/phiresky/sqlite-zstd)
with a trained dictionary as a row in the benchmark. It is the first thing
people will compare against.

TODO(markovejnovic): a read benchmark: one point read and one full-group scan,
inline against packed.

## Getting Started

Download a release of smolqlite off
[GitHub Releases](https://github.com/atuinsh/smolqlite/releases).

TODO(markovejnovic): there are no releases yet. Cut one with Linux x86-64 and
arm64 and macOS arm64 builds.

Load it in `sqlite3` (3.44 or newer):

```sql
.load ./smolqlite
```

You can enable smolqlite on a column by running
`smolqlite_column(table, column, options_json)`:

```sql
-- Create a mock table. You can use smolqlite on an existing table.
CREATE TABLE messages(
  session TEXT NOT NULL,
  idx INTEGER NOT NULL,
  body TEXT,
  UNIQUE (session, idx)
);

-- Enable smolqlite on one of your columns.
SELECT smolqlite_column(
  'messages',
  'body',
  '{"group": "session", "order": "idx"}'
);
```

Rows are only merged with other rows of the same `group`, sorted by `order`.
Together, the two columns must be `UNIQUE` and `NOT NULL`, and `order` must hold
integers.

`smolqlite_column` will:

- Rename the `body` column to `body_inline`.
- Add a generated `body` column, which transparently returns the underlying
  data.
- Create private `_smolqlite_*` tables, indexes and triggers that keep track of
  merged rows.

You can keep reading from `body` as before.

> [!IMPORTANT]
>
> Writes **must** go to `body_inline`,
> since SQLite does not allow writing to a generated column:
>
> ```sql
> INSERT INTO messages(session, idx, body_inline) VALUES ('a', 1, 'hello');
> UPDATE messages SET body_inline = 'hi' WHERE session = 'a' AND idx = 1;
> SELECT body FROM messages WHERE session = 'a' AND idx = 1;
> ```

From here on, every connection that uses `messages` needs to load smolqlite.

You **must** periodically call `smolqlite_service(timeout_ms)`, which performs
the merging and compression:

```sql
SELECT smolqlite_service(1000);
```

This collects rows into chunks as required, compresses the chunks, and stores
them in a private `_smolqlite_<id>_chunks` table. It stops roughly after
`timeout_ms`, which can be at most 65535.

TODO(markovejnovic): how often to call it, and from where (a background
thread, a cron job).

> [!NOTE]
>
> smolqlite packs a group once its newest row has been idle for
> `idle_time_ms`, one day by default. It learns how old rows are from its own
> `smolqlite_service` calls, so the first call packs nothing. To get it to
> merge right away, pass a tier with no idle time:
>
> ```sql
> SELECT smolqlite_column(
>   'messages',
>   'body',
>   '{"group": "session", "order": "idx",
>     "tiers": [{"idle_time_ms": 0, "chunk_size_bytes": 262144, "level": 3}]}'
> );
> ```

Packing alone doesn't shrink disk usage (as a matter of fact it grows it). You
need to `VACUUM`.

## How it works

TODO(markovejnovic)

## Trade-offs

TODO(markovejnovic)

## Building

smolqlite builds with [buck2](https://buck2.build) and LLVM 23:

```sh
buck2 build -m release //:smolqlite --show-output
buck2 test //...
```

`buck2 run //:sqlite` opens a `sqlite3` shell with smolqlite already loaded.

### From Rust

The `smolqlite` crate compiles smolqlite into a Rust program and links it with the SQLite from
`libsqlite3-sys`, which rusqlite and sqlx also use. `register_auto_extension()` loads smolqlite
into every connection that the program opens afterwards:

```toml
[dependencies]
smolqlite = { git = "https://github.com/atuinsh/smolqlite" }
```

The build needs LLVM 23 as well. It looks for LLVM in the same places as buck2, and
`SMOLQLITE_LLVM_ROOT` or `CXX` overrides the location. On Linux, the program links LLVM's
`libc++` dynamically.

## Validation

`buck2 test //...` and `buck2 test -m asan_ubsan //...` run unit and E2E tests
in CI, linting and formatting.

Fuzzing is done manually:

```sh
buck2 build -m release -m libfuzzer //test/fuzz/...  # -m afl or -m afl_cmplog for AFL++
```

## License

smolqlite is released under [MIT](LICENSE).
