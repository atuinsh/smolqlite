#!/bin/sh
# Usage: check_llvm_version.sh <llvm root> <major version> <output>
# Fails unless <llvm root> holds LLVM <major version>, then writes the full version to <output>.
set -eu

config="$1/bin/llvm-config"
if [ ! -x "$config" ]; then
  echo "no LLVM at $1: install LLVM $2, or set [llvm] root in .buckconfig.local" >&2
  exit 1
fi

found=$("$config" --version)
case "$found" in
  "$2".*) printf '%s\n' "$found" >"$3" ;;
  *)
    echo "LLVM $2 is required, but $1 holds LLVM $found:" \
      "install LLVM $2, or set [llvm] root in .buckconfig.local" >&2
    exit 1
    ;;
esac
