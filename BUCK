export_file(
  name = ".clang-format",
  visibility = ["toolchains//..."],
)

export_file(
  name = ".clang-tidy",
  visibility = ["toolchains//..."],
)

export_file(
  name = ".iwyu.imp",
  visibility = ["toolchains//..."],
)

cxx_library(
  name = "lib",
  srcs = glob(["lib/**/*.cpp"], exclude = ["lib/smolqlite.cpp"]),
  exported_deps = [
    "//sqlextpp:sqlextpp",
    "//tpac:tpac",
    "third_party//fmt:fmt",
  ],
  exported_headers = {
    path.removeprefix("lib/"): path
    for path in glob(["lib/**/*.hpp"])
  },
  header_namespace = "smolqlite",
  preferred_linkage = "static",
  deps = [
    "third_party//sqlite:sqlite3ext",
    "third_party//yyjson:yyjson",
    "third_party//zstd:zstd",
  ],
  visibility = ["//test/..."],
)

cxx_library(
  name = "smolqlite",
  srcs = ["lib/smolqlite.cpp"],
  preferred_linkage = "shared",
  soname = "smolqlite.$(ext)",
  deps = [":lib"],
  visibility = ["//test/..."],
)

cxx_library(
  name = "extension",
  srcs = ["lib/smolqlite.cpp"],
  preferred_linkage = "static",
  deps = [":lib"],
  visibility = ["//test/..."],
)

command_alias(
  name = "sqlite",
  args = ["-cmd", ".load $(location :smolqlite[shared]) sqlite3_smolqlite_init"],
  exe = "third_party//sqlite:shell",
)

cxx_test(
  name = "test",
  srcs = glob(["test/unit/**/*.cpp"]),
  deps = [
    ":lib",
    "//sqlextpp:testing",
    "third_party//catch2:catch2",
  ],
)

export_file(name = "test/fixtures/v0.1.0.db")

cxx_test(
  name = "e2e",
  srcs = glob(["test/e2e/**/*.cpp"]),
  env = {
    "SMOLQLITE_EXTENSION": "$(location :smolqlite[shared])",
    "SMOLQLITE_V0_1_0_DB": "$(location :test/fixtures/v0.1.0.db)",
  },
  deps = [
    "//test/support/sqlutils:sqlutils",
    "third_party//catch2:catch2",
  ],
)
