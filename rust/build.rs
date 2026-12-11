//! Compiles smolqlite into a static library for the `smolqlite` crate.
//!
//! The C++ is built the way buck2 builds `//:extension`: every source under `lib/` and
//! `sqlextpp/src/`, against SQLite's extension headers. It links the SQLite and zstd that the
//! rest of the program uses: `libsqlite3-sys` and `zstd-sys` hand over their headers as
//! `DEP_SQLITE3_INCLUDE` and `DEP_ZSTD_INCLUDE`. yyjson comes from the `rust/yyjson` submodule,
//! pinned to the release that `third_party/yyjson/BUCK` downloads.
//!
//! smolqlite needs the C++26 library of LLVM 23's libc++, as `.buckconfig` says. Unless `CXX`
//! names a compiler, the build uses `clang++` from `SMOLQLITE_LLVM_ROOT`, or else from where
//! `bzl/toolchains/BUCK` looks: Homebrew's `llvm@23` on macOS and apt.llvm.org's `llvm-23` on
//! Linux.
//!
//! buck2 maps `include/` of `sqlextpp` and `tpac` to `sqlextpp/` and `tpac/` in include paths.
//! cc has no header maps, so the headers are copied into `OUT_DIR` under those names.

use std::env;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

/// Preprocessor flags that `third_party/yyjson/BUCK` exports to yyjson and everything using it.
const YYJSON_DEFINES: [(&str, &str); 5] = [
    ("YYJSON_DISABLE_FAST_FP_CONV", "1"),
    ("YYJSON_DISABLE_INCR_READER", "1"),
    ("YYJSON_DISABLE_NON_STANDARD", "1"),
    ("YYJSON_DISABLE_UTILS", "1"),
    ("yyjson_api", ""),
];

fn main() -> io::Result<()> {
    let root = PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").expect("cargo sets it"));
    let out = PathBuf::from(env::var_os("OUT_DIR").expect("cargo sets it"));
    let headers = out.join("include");

    for dir in [
        "lib",
        "sqlextpp/include",
        "sqlextpp/src",
        "tpac/include",
        "rust/yyjson/src",
    ] {
        println!("cargo:rerun-if-changed={}", root.join(dir).display());
    }

    copy_tree(&root.join("sqlextpp/include"), &headers.join("sqlextpp"))?;
    copy_tree(&root.join("tpac/include"), &headers.join("tpac"))?;

    let yyjson = root.join("rust/yyjson/src");
    if !yyjson.join("yyjson.c").exists() {
        panic!(
            "{} is empty; run `git submodule update --init rust/yyjson`",
            yyjson.display()
        );
    }

    let dep_includes: Vec<PathBuf> = ["DEP_SQLITE3_INCLUDE", "DEP_ZSTD_INCLUDE"]
        .into_iter()
        .filter_map(env::var_os)
        .map(PathBuf::from)
        .collect();

    let mut c = cc::Build::new();
    c.file(yyjson.join("yyjson.c")).warnings(false);
    for (name, value) in YYJSON_DEFINES {
        c.define(name, value);
    }
    c.compile("smolqlite_yyjson");

    let mut cxx = cc::Build::new();
    if let Some(root) = llvm_root() {
        cxx.compiler(root.join("bin/clang++"));
        println!(
            "cargo:rustc-link-search=native={}",
            root.join("lib").display()
        );
    }
    cxx.cpp(true)
        .cpp_set_stdlib("c++")
        .std("c++26")
        .include(&headers)
        .include(&yyjson)
        .includes(&dep_includes)
        .files(sources(&root.join("lib"))?)
        .files(sources(&root.join("sqlextpp/src"))?);
    for (name, value) in YYJSON_DEFINES {
        cxx.define(name, value);
    }
    for (name, value) in missing_sqlite_constants(&dep_includes)? {
        cxx.define(name, value);
    }
    if env::var_os("CARGO_CFG_DEBUG_ASSERTIONS").is_none() {
        cxx.define("NDEBUG", None);
    }
    cxx.compile("smolqlite");
    // The exception and new/delete symbols live in libc++abi. Apple's libc++ re-exports them,
    // but on Linux rustc's linker only finds them when libc++abi is on the link line itself.
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux") {
        println!("cargo:rustc-link-lib=c++abi");
    }

    Ok(())
}

/// The LLVM install to build with, unless `CXX` names a compiler.
fn llvm_root() -> Option<PathBuf> {
    println!("cargo:rerun-if-env-changed=CXX");
    println!("cargo:rerun-if-env-changed=SMOLQLITE_LLVM_ROOT");
    if env::var_os("CXX").is_some() {
        return None;
    }
    if let Some(root) = env::var_os("SMOLQLITE_LLVM_ROOT") {
        return Some(PathBuf::from(root));
    }
    let default = match env::var("CARGO_CFG_TARGET_OS").as_deref() {
        Ok("macos") => "/opt/homebrew/opt/llvm@23",
        Ok("linux") => "/usr/lib/llvm-23",
        _ => return None,
    };
    Some(PathBuf::from(default)).filter(|root| root.join("bin/clang++").exists())
}

/// The constants `sqlextpp/include/sql3/db_config.hpp` names that the linked SQLite's
/// `sqlite3.h` predates, with their values from SQLite 3.54.
///
/// `libsqlite3-sys` below 0.38 bundles SQLite 3.51, and sqlx 0.9 holds programs there. Nothing
/// passes these to `sqlite3_db_config`, so naming them is enough to compile.
fn missing_sqlite_constants(includes: &[PathBuf]) -> io::Result<Vec<(&'static str, &'static str)>> {
    const SINCE_3_52: [(&str, &str); 1] = [("SQLITE_DBCONFIG_FP_DIGITS", "1023")];

    let Some(header) = includes
        .iter()
        .map(|dir| dir.join("sqlite3.h"))
        .find(|h| h.exists())
    else {
        return Ok(Vec::new());
    };
    let header = fs::read_to_string(header)?;
    Ok(SINCE_3_52
        .into_iter()
        .filter(|(name, _)| !header.contains(&format!("#define {name} ")))
        .collect())
}

/// Every `.cpp` under `dir`, sorted so the archive is the same from build to build.
fn sources(dir: &Path) -> io::Result<Vec<PathBuf>> {
    let mut found = Vec::new();
    for entry in fs::read_dir(dir)? {
        let path = entry?.path();
        if path.is_dir() {
            found.extend(sources(&path)?);
        } else if path.extension().is_some_and(|ext| ext == "cpp") {
            found.push(path);
        }
    }
    found.sort();
    Ok(found)
}

fn copy_tree(from: &Path, to: &Path) -> io::Result<()> {
    fs::create_dir_all(to)?;
    for entry in fs::read_dir(from)? {
        let path = entry?.path();
        let target = to.join(path.file_name().expect("read_dir yields named entries"));
        if path.is_dir() {
            copy_tree(&path, &target)?;
        } else {
            fs::copy(&path, &target)?;
        }
    }
    Ok(())
}
