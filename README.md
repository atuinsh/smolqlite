# smolqlite

[![CodSpeed](https://img.shields.io/endpoint?url=https://codspeed.io/badge.json)](https://app.codspeed.io/atuinsh/smolqlite?utm_source=badge)

smolqlite is a SQLite extension for automatically compressing on-disk `TEXT`
and `BLOB` data.

TODO benchmarks

smolqlite works by merging rows into chunks, and then compressing them with
`zstd`.

## Getting Started

Download a release of smolqlite off
[GitHub Releases](https://github.com/atuinsh/smolqlite/releases).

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

> [!WARN]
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
`timeout_ms`.

> [!WARN]
>
> smolqlite packs data based on age. Do not expect the first
> `smolqlite_service(timeout_ms)` call to do anything, consequently.

## License

smolqlite is released under [MIT](LICENSE).
