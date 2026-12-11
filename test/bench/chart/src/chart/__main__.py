"""Render smolqlite's benchmark results as SVG charts for the README."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from chart._bars import THEMES, render
from chart._crud import crud_chart
from chart._errors import ChartError
from chart._storage import storage_chart


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="chart", description=__doc__)
    themed = argparse.ArgumentParser(add_help=False)
    themed.add_argument("--theme", choices=sorted(THEMES), required=True)
    charts = parser.add_subparsers(required=True)

    storage = charts.add_parser("storage", parents=[themed], help="database size per layout")
    storage.add_argument("report", type=Path, help="the JSON that `storage --json` writes")
    storage.set_defaults(build=lambda args: storage_chart(args.report))

    crud = charts.add_parser("crud", parents=[themed], help="instructions per operation")
    crud.add_argument("dumps", type=Path, help="the directory Callgrind wrote its dumps to")
    crud.set_defaults(build=lambda args: crud_chart(args.dumps))
    return parser


def main(argv: list[str] | None = None) -> int:
    """Write the chosen chart to stdout as SVG."""
    args = _parser().parse_args(argv)
    try:
        chart = args.build(args)
    except ChartError as err:
        sys.stderr.write(f"chart: {err}\n")
        return 1

    sys.stdout.buffer.write(render(chart, THEMES[args.theme]).encode())
    return 0


if __name__ == "__main__":
    sys.exit(main())
