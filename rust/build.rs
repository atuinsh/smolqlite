use std::env;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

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

    copy_headers(&root.join("lib"), &headers.join("smolqlite"))?;
    copy_headers(&root.join("sqlextpp/include"), &headers.join("sqlextpp"))?;
    copy_headers(&root.join("tpac/include"), &headers.join("tpac"))?;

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
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux") {
        println!("cargo:rustc-link-lib=c++abi");
    }

    Ok(())
}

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

fn copy_headers(from: &Path, to: &Path) -> io::Result<()> {
    fs::create_dir_all(to)?;
    for entry in fs::read_dir(from)? {
        let path = entry?.path();
        let target = to.join(path.file_name().expect("read_dir yields named entries"));
        if path.is_dir() {
            copy_headers(&path, &target)?;
        } else if path.extension().is_some_and(|ext| ext == "hpp") {
            fs::copy(&path, &target)?;
        }
    }
    Ok(())
}
