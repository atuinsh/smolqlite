use std::ffi::{c_char, c_int};

use libsqlite3_sys::{SQLITE_OK, sqlite3, sqlite3_api_routines, sqlite3_auto_extension};
extern crate zstd_sys as _;

unsafe extern "C" {
    fn sqlite3_smolqlite_init(
        db: *mut sqlite3,
        err: *mut *mut c_char,
        api: *const sqlite3_api_routines,
    ) -> c_int;
}

#[derive(Debug, thiserror::Error)]
#[error("sqlite3_auto_extension failed with code {0}")]
pub struct RegisterError(pub c_int);

pub fn register_auto_extension() -> Result<(), RegisterError> {
    let code = unsafe { sqlite3_auto_extension(Some(sqlite3_smolqlite_init)) };
    if code == SQLITE_OK {
        Ok(())
    } else {
        Err(RegisterError(code))
    }
}
