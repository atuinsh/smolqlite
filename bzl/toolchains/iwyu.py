from __future__ import annotations

import json
import os
import shlex
import struct
import subprocess
import sys
import tempfile
from collections.abc import Iterable, Iterator
from itertools import pairwise

_HMAP_MAGIC = b"pamh"
_HMAP_HEADER = struct.Struct("<4sHHIIII")
_HMAP_BUCKET = struct.Struct("<III")


def _expand_argsfiles(args: Iterable[str]) -> Iterator[str]:
    for arg in args:
        if not arg.startswith("@"):
            yield arg
            continue
        with open(arg[1:]) as argsfile:
            yield from _expand_argsfiles(shlex.split(argsfile.read()))


def _hmap_entries(path: str) -> Iterator[tuple[str, str]]:
    with open(path, "rb") as hmap:
        data = hmap.read()
    magic, _, _, strings, _, buckets, _ = _HMAP_HEADER.unpack_from(data)
    if magic != _HMAP_MAGIC:
        msg = f"{path} is not a header map"
        raise ValueError(msg)

    def string(offset: int) -> str:
        start = strings + offset
        return data[start : data.index(b"\0", start)].decode()

    for bucket in range(buckets):
        key, prefix, suffix = _HMAP_BUCKET.unpack_from(
            data, _HMAP_HEADER.size + bucket * _HMAP_BUCKET.size
        )
        if key:
            yield string(key), string(prefix) + string(suffix)


def _is_self_mapping(entry: tuple[str, str]) -> bool:
    key, header = entry
    return key == header


def _mappings(args: list[str]) -> list[dict[str, list[str]]]:
    spellings: dict[str, str] = {}
    for flag, path in pairwise(_expand_argsfiles(args)):
        if flag not in ("-I", "-isystem") or not path.endswith(".hmap"):
            continue
        for key, header in sorted(_hmap_entries(path), key=_is_self_mapping):
            spelling = f"<{key}>" if flag == "-isystem" else f'"{key}"'
            spellings.setdefault(header, spelling)
    return [
        {"include": [f'"{os.path.abspath(header)}"', "private", spelling, "public"]}
        for header, spelling in spellings.items()
    ]


def main() -> int:
    iwyu, *args = sys.argv[1:]
    with tempfile.NamedTemporaryFile("w", suffix=".imp") as mapping_file:
        json.dump(_mappings(args), mapping_file)
        mapping_file.flush()
        command = [iwyu, "-Xiwyu", f"--mapping_file={mapping_file.name}", *args]
        return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    sys.exit(main())
