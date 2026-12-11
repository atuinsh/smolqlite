//! smolqlite, statically linked, for Rust programs whose SQLite comes from `libsqlite3-sys`:
//! rusqlite and sqlx among them.
//!
//! [`register_auto_extension`] loads smolqlite into every connection the process opens
//! afterwards, so a connection pool needs no per-connection hook. Use the SQL functions from
//! there on, as the [README](https://github.com/atuinsh/smolqlite#getting-started) describes.

use std::ffi::{c_char, c_int};

use libsqlite3_sys::{SQLITE_OK, sqlite3, sqlite3_api_routines, sqlite3_auto_extension};
// The C++ calls zstd, and no Rust does, so link it by name.
extern crate zstd_sys as _;

unsafe extern "C" {
    /// The entry point `lib/smolqlite.cpp` defines through `SQLEXTPP`.
    fn sqlite3_smolqlite_init(
        db: *mut sqlite3,
        err: *mut *mut c_char,
        api: *const sqlite3_api_routines,
    ) -> c_int;
}

/// SQLite refused to register smolqlite.
#[derive(Debug, thiserror::Error)]
#[error("sqlite3_auto_extension failed with code {0}")]
pub struct RegisterError(pub c_int);

/// Load smolqlite into every SQLite connection the process opens from now on.
///
/// Connections opened before the call go without it. Calling it again does nothing.
pub fn register_auto_extension() -> Result<(), RegisterError> {
    // SAFETY: SQLite calls the entry point with the arguments of an extension's init function,
    // which is the signature `sqlite3_smolqlite_init` has.
    let code = unsafe { sqlite3_auto_extension(Some(sqlite3_smolqlite_init)) };
    if code == SQLITE_OK {
        Ok(())
    } else {
        Err(RegisterError(code))
    }
}

#[cfg(test)]
mod tests {
    use rusqlite::Connection;

    use super::register_auto_extension;

    #[test]
    fn registered_connections_pack_and_read_back() {
        register_auto_extension().unwrap();
        register_auto_extension().unwrap();
        let db = Connection::open_in_memory().unwrap();
        db.execute_batch(
            "CREATE TABLE messages (session INTEGER NOT NULL, idx INTEGER NOT NULL, body TEXT, \
             UNIQUE (session, idx));
             SELECT smolqlite_column('messages', 'body', '{\"group\": \"session\", \"order\": \
             \"idx\", \"tiers\": [{\"idle_time_ms\": 0, \"chunk_size_bytes\": 4096, \"level\": \
             3}]}');",
        )
        .unwrap();
        for idx in 0..64 {
            db.execute(
                "INSERT INTO messages (session, idx, body_inline) VALUES (1, ?1, ?2)",
                (idx, format!("message {idx} ").repeat(16)),
            )
            .unwrap();
        }
        for _ in 0..2 {
            db.query_row("SELECT smolqlite_service(1000)", [], |_| Ok(()))
                .unwrap();
        }

        let packed: i64 = db
            .query_row(
                "SELECT count(*) FROM messages WHERE body_inline = x''",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(packed, 64);
        let body: String = db
            .query_row("SELECT body FROM messages WHERE idx = 17", [], |row| {
                row.get(0)
            })
            .unwrap();
        assert_eq!(body, "message 17 ".repeat(16));
    }
}
