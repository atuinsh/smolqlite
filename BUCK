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
  name = "sqlite_pack",
  srcs = glob(["lib/**/*.cpp"]),
  header_namespace = "sqlite_pack",
  headers = {
    path.removeprefix("lib/"): path
    for path in glob(["lib/**/*.hpp"])
  },
  preferred_linkage = "shared",
  soname = "sqlite_pack.$(ext)",
  deps = [
    "//sqlextpp:sqlextpp",
    "third_party//sqlite:sqlite3ext",
    "third_party//yyjson:yyjson",
  ],
)

command_alias(
  name = "sqlite",
  args = ["-cmd", ".load $(location :sqlite_pack[shared]) sqlite3_sqlitemerge_init"],
  exe = "third_party//sqlite:shell",
)
