use std::{env, error::Error, fs, path::PathBuf};

use glob::glob;

fn main() -> Result<(), Box<dyn Error>> {
    let os = env::var("CARGO_CFG_TARGET_OS")?;
    let headers = prepare_headers()?;
    println!("cargo:rerun-if-changed=sqlextpp/src");
    println!("cargo:rerun-if-changed=third_party/fmt");
    println!("cargo:rerun-if-changed=third_party/yyjson");

    let mut build = cc::Build::new();
    build
        .include("third_party/yyjson")
        .define("YYJSON_DISABLE_FAST_FP_CONV", "1")
        .define("YYJSON_DISABLE_INCR_READER", "1")
        .define("YYJSON_DISABLE_NON_STANDARD", "1")
        .define("YYJSON_DISABLE_UTILS", "1")
        .define("yyjson_api", "");
    build
        .clone()
        .file("third_party/yyjson/yyjson.c")
        .warnings(false)
        .compile("smolqlite_yyjson");

    let llvm = llvm_root(&os);
    if let Some(root) = &llvm {
        build.compiler(root.join("bin/clang++"));
        println!(
            "cargo:rustc-link-search=native={}",
            root.join("lib").display()
        );
    }
    let static_libcxx = llvm.is_some() && os == "linux";
    if static_libcxx {
        build.cpp_set_stdlib("c++").cpp_link_stdlib_static(true);
    }
    if env::var_os("CARGO_CFG_DEBUG_ASSERTIONS").is_none() {
        build.define("NDEBUG", None);
    }

    let includes = ["DEP_SQLITE3_INCLUDE", "DEP_ZSTD_INCLUDE"]
        .into_iter()
        .filter_map(env::var_os);
    let sources = glob("lib/**/*.cpp")?
        .chain(glob("sqlextpp/src/**/*.cpp")?)
        .collect::<Result<Vec<_>, _>>()?;
    build.cpp(true);
    if build.try_get_compiler()?.is_like_msvc() {
        build.std("c++latest").flag("/EHsc").flag("/utf-8");
    } else {
        build.std("c++23");
    }
    build
        .include(headers)
        .include("third_party/fmt/include")
        .includes(includes)
        .files(sources)
        .file("third_party/fmt/src/format.cc")
        .compile("smolqlite");
    if static_libcxx {
        println!("cargo:rustc-link-lib=static:-bundle=c++abi");
    }
    Ok(())
}

fn prepare_headers() -> Result<PathBuf, Box<dyn Error>> {
    let headers = PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("include");
    if headers.exists() {
        fs::remove_dir_all(&headers)?;
    }
    for (dir, namespace) in [
        ("lib", "smolqlite"),
        ("sqlextpp/include", "sqlextpp"),
        ("tpac/include", "tpac"),
    ] {
        println!("cargo:rerun-if-changed={dir}");
        for path in glob(&format!("{dir}/**/*.hpp"))? {
            let path = path?;
            let dest = headers.join(namespace).join(path.strip_prefix(dir)?);
            fs::create_dir_all(dest.parent().unwrap())?;
            fs::copy(path, dest)?;
        }
    }
    Ok(headers)
}

fn llvm_root(os: &str) -> Option<PathBuf> {
    println!("cargo:rerun-if-env-changed=CXX");
    println!("cargo:rerun-if-env-changed=SMOLQLITE_LLVM_ROOT");
    if env::var_os("CXX").is_some() {
        return None;
    }
    env::var_os("SMOLQLITE_LLVM_ROOT")
        .map(PathBuf::from)
        .or_else(|| {
            let root = PathBuf::from(match os {
                "macos" => "/opt/homebrew/opt/llvm@23",
                "linux" => "/usr/lib/llvm-23",
                _ => return None,
            });
            root.join("bin/clang++").is_file().then_some(root)
        })
}
