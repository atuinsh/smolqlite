#!/bin/sh
set -eu

iwyu="$1/bin/include-what-you-use"
if [ ! -x "$iwyu" ]; then
  echo "no include-what-you-use at $1: install it, or set [iwyu] root in .buckconfig.local" >&2
  exit 1
fi

found=$("$iwyu" --version)
case "$found" in
  *" clang version $2."*) printf '%s\n' "$found" >"$3" ;;
  *)
    echo "include-what-you-use built on LLVM $2 is required, but $iwyu is \"$found\":" \
      "install it, or set [iwyu] root in .buckconfig.local" >&2
    exit 1
    ;;
esac
