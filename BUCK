# Inputs of the clang-format and clang-tidy actions, so editing either reruns the lints.
export_file(
  name = ".clang-format",
  visibility = ["toolchains//..."],
)

export_file(
  name = ".clang-tidy",
  visibility = ["toolchains//..."],
)

cxx_library(
  name = "lib",
  srcs = glob(["lib/**/*.cpp"], exclude = ["lib/smolqlite.cpp"]),
  exported_deps = [
    "//sqlextpp:sqlextpp",
    "//tpac:tpac",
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
)

cxx_library(
  name = "smolqlite",
  srcs = ["lib/smolqlite.cpp"],
  preferred_linkage = "shared",
  soname = "smolqlite.$(ext)",
  deps = [":lib"],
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

cxx_test(
  name = "e2e",
  srcs = glob(["test/e2e/**/*.cpp"]),
  env = {"SMOLQLITE_EXTENSION": "$(location :smolqlite[shared])"},
  headers = {
    path.removeprefix("test/"): path
    for path in glob(["test/e2e/**/*.hpp"])
  },
  deps = [
    "//sqlextpp:testing",
    "third_party//catch2:catch2",
  ],
)
