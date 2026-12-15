"""Instructions per operation on agent transcripts, relative to plain SQLite."""

from __future__ import annotations

import re
from dataclasses import dataclass
from typing import TYPE_CHECKING

from chart._bars import Bar, Chart, Hue, Row, Scale, Series
from chart._errors import ChartError

if TYPE_CHECKING:
    from pathlib import Path


@dataclass(frozen=True)
class _Operation:
    label: str
    benchmark: str
    smolqlite_capture: str

    @property
    def plain(self) -> str:
        return f"{self.benchmark}[transcripts_plain]"

    @property
    def smolqlite(self) -> str:
        return f"{self.benchmark}[{self.smolqlite_capture}]"


_OPERATIONS = (
    _Operation("Insert a group", "WriteGroup", "transcripts_smolqlite"),
    _Operation("Read a row", "ReadRow", "transcripts_smolqlite_256KiB_zstd3"),
    _Operation("Read a group", "ReadGroup", "transcripts_smolqlite_256KiB_zstd3"),
    _Operation("Update a row", "UpdateRow", "transcripts_smolqlite"),
    _Operation("Delete a row", "DeleteRow", "transcripts_smolqlite"),
    _Operation("Delete a group", "DeleteGroup", "transcripts_smolqlite"),
)

_TRIGGER = re.compile(
    r"^desc: Trigger: Client Request: .*::(?P<benchmark>\w+\[\w+\])$", re.MULTILINE
)
_TOTALS = re.compile(r"^totals: (?P<instructions>\d+)$", re.MULTILINE)
_ONE_DECIMAL_BELOW = 10
_TIMES = "\N{MULTIPLICATION SIGN}"


def _instructions_in(dump: Path) -> tuple[str, int] | None:
    try:
        text = dump.read_text()
    except OSError as err:
        msg = f"cannot read the Callgrind dump {dump}: {err}"
        raise ChartError(msg) from err
    trigger = _TRIGGER.search(text)
    if trigger is None:
        return None
    totals = _TOTALS.search(text)
    if totals is None:
        msg = f"the Callgrind dump {dump} has no totals line"
        raise ChartError(msg)
    return trigger["benchmark"], int(totals["instructions"])


def _instructions(dumps: Path) -> dict[str, int]:
    """Read the instructions each benchmark ran, from the dumps CodSpeed's hooks trigger."""
    try:
        paths = sorted(dumps.iterdir())
    except OSError as err:
        msg = f"cannot list the Callgrind dumps in {dumps}: {err}"
        raise ChartError(msg) from err
    counts: dict[str, int] = {}
    for path in paths:
        found = _instructions_in(path)
        if found is None:
            continue
        benchmark, instructions = found
        if benchmark in counts:
            msg = f"{dumps} has two Callgrind dumps for {benchmark}"
            raise ChartError(msg)
        counts[benchmark] = instructions
    return counts


def _count(counts: dict[str, int], benchmark: str, dumps: Path) -> int:
    count = counts.get(benchmark)
    if count is None:
        msg = f"{dumps} has no Callgrind dump for {benchmark}; did --benchmark_filter skip it?"
        raise ChartError(msg)
    if count == 0:
        msg = f"Callgrind counted no instructions for {benchmark}"
        raise ChartError(msg)
    return count


def _ratio(counts: dict[str, int], operation: _Operation, dumps: Path) -> float:
    ratio = _count(counts, operation.smolqlite, dumps) / _count(counts, operation.plain, dumps)
    # The bars are drawn from the rounded ratio too, so the SVG, and the commit the bot makes
    # for it, only change when a printed ratio does.
    return round(ratio, 1) if ratio < _ONE_DECIMAL_BELOW else float(round(ratio))


def _times(ratio: float) -> str:
    return f"{ratio:.1f}{_TIMES}" if ratio < _ONE_DECIMAL_BELOW else f"{ratio:.0f}{_TIMES}"


def _bar(ratio: float) -> Bar:
    return Bar(ratio, _times(ratio))


def _tick(ratio: float) -> str:
    return f"{ratio:g}{_TIMES}"


def crud_chart(dumps: Path) -> Chart:
    """Chart smolqlite's instructions per operation against plain SQLite's."""
    counts = _instructions(dumps)
    rows = tuple(
        Row(label=operation.label, bars=(_bar(_ratio(counts, operation, dumps)),))
        for operation in _OPERATIONS
    )

    return Chart(
        title="Instructions per operation, relative to plain SQLite",
        subtitle=(
            "Agent transcripts, 256 KiB chunks at level 3. Counted by Callgrind, log scale. "
            "Lower is better."
        ),
        description=" ".join(
            f"{row.label}: smolqlite runs {row.bars[0].label} the instructions of plain SQLite."
            for row in rows
        ),
        series=(Series("smolqlite", Hue.BLUE),),
        rows=rows,
        scale=Scale.LOG,
        reference=1.0,
        reference_label=f"plain SQLite, {_tick(1.0)}",
        format_tick=_tick,
    )
