"""Database sizes from the storage benchmark, relative to plain SQLite."""

from __future__ import annotations

import json
from dataclasses import dataclass
from typing import TYPE_CHECKING, NotRequired, TypedDict, cast

from chart._bars import Chart, Hue, Row, Scale, Series
from chart._errors import ChartError

if TYPE_CHECKING:
    from collections.abc import Callable
    from pathlib import Path


class _RawLayout(TypedDict):
    kind: str
    packed_bytes: int
    vacuumed_bytes: int
    chunk_size_bytes: NotRequired[int]
    level: NotRequired[int]


class _RawDataset(TypedDict):
    name: str
    layouts: list[_RawLayout]


class _RawReport(TypedDict):
    datasets: list[_RawDataset]


@dataclass(frozen=True)
class _Tier:
    chunk_size_bytes: int
    level: int

    @property
    def label(self) -> str:
        return (
            f"smolqlite ({self.chunk_size_bytes // _BYTES_PER_KIB} KiB chunks, level {self.level})"
        )


@dataclass(frozen=True)
class _Dataset:
    name: str
    plain_bytes: int
    smolqlite_bytes: int
    zstd_per_row_bytes: int

    @property
    def title(self) -> str:
        return self.name.replace("_", " ").capitalize()

    @property
    def smolqlite(self) -> float:
        return self.smolqlite_bytes / self.plain_bytes

    @property
    def zstd_per_row(self) -> float:
        return self.zstd_per_row_bytes / self.plain_bytes


_BYTES_PER_KIB = 1024
_BYTES_PER_MIB = 1024 * 1024
_SHOWN_TIER = _Tier(chunk_size_bytes=256 * _BYTES_PER_KIB, level=3)
_ZSTD_PER_ROW = "zstd per row"
_WHOLE_MIB_FROM = 10


def _read_report(path: Path) -> _RawReport:
    try:
        return cast("_RawReport", json.loads(path.read_text()))
    except (OSError, json.JSONDecodeError) as err:
        msg = f"cannot read the storage report {path}: {err}"
        raise ChartError(msg) from err


def _vacuumed_bytes(
    dataset: _RawDataset, wanted: str, predicate: Callable[[_RawLayout], bool]
) -> int:
    layout = next((layout for layout in dataset["layouts"] if predicate(layout)), None)
    if layout is None:
        msg = f"the storage report has no {wanted} layout for {dataset['name']}"
        raise ChartError(msg)
    return layout["vacuumed_bytes"]


def _is_shown_tier(layout: _RawLayout) -> bool:
    if layout["kind"] != "smolqlite":
        return False
    tier = _Tier(chunk_size_bytes=layout.get("chunk_size_bytes", 0), level=layout.get("level", 0))
    return tier == _SHOWN_TIER


def _dataset(raw: _RawDataset) -> _Dataset:
    return _Dataset(
        name=raw["name"],
        plain_bytes=_vacuumed_bytes(raw, "plain", lambda layout: layout["kind"] == "plain"),
        smolqlite_bytes=_vacuumed_bytes(raw, _SHOWN_TIER.label, _is_shown_tier),
        zstd_per_row_bytes=_vacuumed_bytes(
            raw, _ZSTD_PER_ROW, lambda layout: layout["kind"] == "zstd_per_row"
        ),
    )


def _mib(size_bytes: int) -> str:
    mib = size_bytes / _BYTES_PER_MIB
    return f"{mib:.0f} MiB" if mib >= _WHOLE_MIB_FROM else f"{mib:.1f} MiB"


def _percent(ratio: float) -> str:
    return f"{ratio * 100:.0f}%"


def _description(datasets: list[_Dataset]) -> str:
    return " ".join(
        f"{dataset.title}: {_SHOWN_TIER.label} {_percent(dataset.smolqlite)}, "
        f"{_ZSTD_PER_ROW} {_percent(dataset.zstd_per_row)} "
        f"of {_mib(dataset.plain_bytes)} in plain SQLite."
        for dataset in datasets
    )


def storage_chart(report: Path) -> Chart:
    """Chart each dataset's size with smolqlite and with zstd per row against plain SQLite."""
    datasets = [_dataset(raw) for raw in _read_report(report)["datasets"]]
    if not datasets:
        msg = f"the storage report {report} has no datasets"
        raise ChartError(msg)
    return Chart(
        title="Database size, relative to plain SQLite",
        subtitle="File size after VACUUM. Lower is better.",
        description=_description(datasets),
        series=(Series(_SHOWN_TIER.label, Hue.BLUE), Series(_ZSTD_PER_ROW, Hue.ORANGE)),
        rows=tuple(
            Row(
                label=dataset.title,
                values=(dataset.smolqlite, dataset.zstd_per_row),
                sublabel=f"{_mib(dataset.plain_bytes)} uncompressed",
            )
            for dataset in datasets
        ),
        scale=Scale.LINEAR,
        reference=1.0,
        reference_label="plain SQLite, 100%",
        format_value=_percent,
        format_tick=_percent,
    )
