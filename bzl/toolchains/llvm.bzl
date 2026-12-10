"""LLVM tools from a local install, as targets the C++ toolchain and the lints run.

The install is local rather than an `http_archive` of the release because LLVM does not publish a
macOS build of every release (23.1.6 and 23.1.7 have none). Buck2 does not hash tools that live
outside the repo, so run `buck2 clean` after upgrading LLVM.

For major version N: Homebrew's `llvm@N` on macOS; on Linux, apt.llvm.org's `clang-N lld-N llvm-N
clang-tidy-N clang-format-N libc++-N-dev libc++abi-N-dev`, plus `libclang-rt-N-dev` for
`-m asan_ubsan`.
"""

_TOOLS = [
  "clang",
  "clang++",
  "llvm-ar",
  "llvm-cov",
  "llvm-nm",
  "llvm-objcopy",
  "llvm-profdata",
  "llvm-strip",
]

def _llvm_impl(ctx: AnalysisContext) -> list[Provider]:
  version = ctx.actions.declare_output("version")
  ctx.actions.run(
    cmd_args(
      "/bin/sh", ctx.attrs._check_version, ctx.attrs.root, ctx.attrs.version, version.as_output(),
    ),
    category = "llvm_version",
    local_only = True,
  )

  # Every tool depends on the version check, so a wrong LLVM fails once, naming the fix, before
  # anything compiles.
  def tool(name: str, args = [], hidden = []) -> list[Provider]:
    exe = "{}/bin/{}".format(ctx.attrs.root, name)
    return [DefaultInfo(), RunInfo(cmd_args(exe, args, hidden = [version] + hidden))]

  sub_targets = {name: tool(name) for name in _TOOLS}
  sub_targets["clang-format"] = tool(
    "clang-format",
    args = [cmd_args(ctx.attrs.clang_format_config, format = "--style=file:{}")],
  )

  # The prelude passes clang-tidy to its wrapper as a single argument, so the config cannot be a
  # flag. clang-tidy finds it by walking up from each source; the hidden input reruns tidy when it
  # changes.
  sub_targets["clang-tidy"] = tool("clang-tidy", hidden = [ctx.attrs.clang_tidy_config])

  return [DefaultInfo(default_output = version, sub_targets = sub_targets)]

llvm = rule(
  impl = _llvm_impl,
  attrs = {
    "clang_format_config": attrs.source(),
    "clang_tidy_config": attrs.source(),
    "root": attrs.string(doc = "The install prefix, holding `bin/clang`."),
    "version": attrs.string(doc = "The major version the install must have."),
    "_check_version": attrs.source(default = "toolchains//:check_llvm_version.sh"),
  },
)
