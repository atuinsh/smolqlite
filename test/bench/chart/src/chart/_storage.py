"""Database sizes from the storage benchmark, relative to plain SQLite."""

from __future__ import annotations

import json
from typing import TYPE_CHECKING, TypedDict, cast

from chart._bars import Chart, Hue, Row, Scale, Series
from chart._errors import ChartError

if TYPE_CHECKING:
    from pathlib import Path


class _RawLayout(TypedDict):
    kind: str
    vacuumed_bytes: int


class _RawTier(TypedDict):
    chunks: int
    idle_time_ms: int
    chunk_size_bytes: int
    level: int
    vacuumed_bytes: int


class _RawDataset(TypedDict):
    name: str
    layouts: list[_RawLayout]
    tiers: list[_RawTier]


class _RawReport(TypedDict):
    datasets: list[_RawDataset]


_BYTES_PER_KIB = 1024
_BYTES_PER_MIB = 1024 * 1024
_MS_PER_DAY = 86_400_000
_WHOLE_MIB_FROM = 10
_TIER_HUES = (Hue.BLUE, Hue.TEAL, Hue.PURPLE)
_DEFAULT_TIERS = 2


def _read_report(path: Path) -> _RawReport:
    try:
        return cast("_RawReport", json.loads(path.read_text()))
    except (OSError, json.JSONDecodeError) as err:
        msg = f"cannot read the storage report {path}: {err}"
        raise ChartError(msg) from err


def _vacuumed_bytes(dataset: _RawDataset, kind: str) -> int:
    layout = next((layout for layout in dataset["layouts"] if layout["kind"] == kind), None)
    if layout is None:
        msg = f"the storage report has no {kind} layout for {dataset['name']}"
        raise ChartError(msg)
    return layout["vacuumed_bytes"]


def _mib(size_bytes: int) -> str:
    mib = size_bytes / _BYTES_PER_MIB
    return f"{mib:.0f} MiB" if mib >= _WHOLE_MIB_FROM else f"{mib:.1f} MiB"


def _percent(ratio: float) -> str:
    return f"{ratio:.1%}"


def _tier_series(index: int, tier: _RawTier) -> Series:
    size = tier["chunk_size_bytes"]
    chunks = (
        f"{size // _BYTES_PER_KIB} KiB"
        if size < _BYTES_PER_MIB
        else f"{size / _BYTES_PER_MIB:g} MiB"
    )
    day = tier["idle_time_ms"] / _MS_PER_DAY
    custom = " (custom)" if index >= _DEFAULT_TIERS else ""
    return Series(
        label=f"smolqlite tier {index}{custom}",
        hue=_TIER_HUES[index],
        detail=f"Day {day:g} · {chunks} · zstd {tier['level']}",
    )


def _series(dataset: _RawDataset) -> tuple[Series, ...]:
    if len(dataset.get("tiers", [])) != len(_TIER_HUES):
        msg = f"expected {len(_TIER_HUES)} storage tiers for {dataset['name']}"
        raise ChartError(msg)
    return (
        *(_tier_series(index, tier) for index, tier in enumerate(dataset["tiers"])),
        Series("zstd per row", Hue.ORANGE, "Level 3"),
    )


def _row(dataset: _RawDataset) -> Row:
    plain = _vacuumed_bytes(dataset, "plain")
    name = dataset["name"]
    return Row(
        label="Transcripts (16/group)"
        if name == "transcripts_16_per_group"
        else name.replace("_", " ").capitalize(),
        values=(
            *(tier["vacuumed_bytes"] / plain for tier in dataset["tiers"]),
            _vacuumed_bytes(dataset, "zstd_per_row") / plain,
        ),
        sublabel=f"{_mib(plain)} uncompressed",
        counts=(*(tier["chunks"] for tier in dataset["tiers"]), None),
    )


def _description(rows: tuple[Row, ...], series: tuple[Series, ...]) -> str:
    def describe(row: Row) -> str:
        values = (
            f"{item.label} ({item.detail}) {_percent(ratio)}"
            + (f" in {count:,} chunks" if count is not None else "")
            for item, ratio, count in zip(series, row.values, row.counts, strict=True)
        )
        return f"{row.label} ({row.sublabel}) — " + ", ".join(values)

    return ". ".join(map(describe, rows)) + "."


def storage_chart(report: Path) -> Chart:
    """Compare successive promotions of each dataset with per-row zstd and plain SQLite."""
    datasets = _read_report(report)["datasets"]
    if not datasets:
        msg = f"the storage report {report} has no datasets"
        raise ChartError(msg)
    series = _series(datasets[0])
    if any(_series(dataset) != series for dataset in datasets[1:]):
        msg = "the storage report uses different tiers across datasets"
        raise ChartError(msg)
    rows = tuple(map(_row, datasets))
    return Chart(
        title="Database size, relative to plain SQLite",
        subtitle="File size after VACUUM. Lower is better.",
        description=_description(rows, series),
        series=series,
        rows=rows,
        scale=Scale.LINEAR,
        reference=1.0,
        reference_label="plain SQLite, 100%",
        format_value=_percent,
        format_tick=lambda ratio: f"{ratio:.0%}",
        columns=("Size", "Chunks"),
    )
