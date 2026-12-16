"""Fail unless `root` holds LLVM `major`, then write its full version to `output`."""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path


def main(root: str, major: str, output: str) -> None:
    advice = f"install LLVM {major}, or set [llvm] root in .buckconfig.local"
    # The Windows installer leaves out llvm-config.
    try:
        banner = subprocess.check_output([f"{root}/bin/clang", "--version"], text=True)
    except FileNotFoundError:
        sys.exit(f"no LLVM at {root}: {advice}")

    found = re.search(r"clang version (\S+)", banner)
    version = found[1] if found else banner
    if not version.startswith(f"{major}."):
        sys.exit(
            f"LLVM {major} is required, but {root} holds LLVM {version}: {advice}"
        )

    Path(output).write_text(f"{version}\n")


if __name__ == "__main__":
    main(*sys.argv[1:])
