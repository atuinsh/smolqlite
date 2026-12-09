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
  name = "smolqlite",
  srcs = glob(["lib/**/*.cpp"]),
  header_namespace = "smolqlite",
  headers = {
    path.removeprefix("lib/"): path
    for path in glob(["lib/**/*.hpp"])
  },
  preferred_linkage = "shared",
  soname = "smolqlite.$(ext)",
  deps = [
    "//sqlextpp:sqlextpp",
    "//tpac:tpac",
    "third_party//sqlite:sqlite3ext",
    "third_party//yyjson:yyjson",
    "third_party//zstd:zstd",
  ],
)

command_alias(
  name = "sqlite",
  args = ["-cmd", ".load $(location :smolqlite[shared]) sqlite3_smolqlite_init"],
  exe = "third_party//sqlite:shell",
)
