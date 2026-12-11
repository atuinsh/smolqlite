"""Render the storage benchmark's JSON as an SVG bar chart in GitHub's colors."""

from __future__ import annotations

import argparse
import json
import math
import sys
from dataclasses import dataclass
from html import escape
from pathlib import Path
from typing import TYPE_CHECKING, NotRequired, TypedDict, cast

if TYPE_CHECKING:
    from collections.abc import Callable, Iterator


class ChartError(Exception):
    """The storage report cannot be charted."""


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


@dataclass(frozen=True)
class _Theme:
    text: str
    muted: str
    grid: str
    smolqlite: str
    zstd_per_row: str


@dataclass(frozen=True)
class _Series:
    label: str
    color: str
    bytes_of: Callable[[_Dataset], int]


_BYTES_PER_KIB = 1024
_BYTES_PER_MIB = 1024 * 1024
_SHOWN_TIER = _Tier(chunk_size_bytes=256 * _BYTES_PER_KIB, level=3)

_THEMES = {
    "light": _Theme(
        text="#1f2328",
        muted="#59636e",
        grid="#d1d9e0b3",
        smolqlite="#006edb",
        zstd_per_row="#eb670f",
    ),
    "dark": _Theme(
        text="#f0f6fc",
        muted="#9198a1",
        grid="#3d444db3",
        smolqlite="#0576ff",
        zstd_per_row="#984b10",
    ),
}

_FONT = '-apple-system, BlinkMacSystemFont, "Segoe UI", "Noto Sans", Helvetica, Arial, sans-serif'
_WIDTH = 800
_TITLE_Y = 18
_SUBTITLE_Y = 38
_LEGEND_Y = 66
_REFERENCE_LABEL_Y = 102
_PLOT_TOP = 112
_PLOT_RIGHT_PAD = 48
_BAR_HEIGHT = 16
_BAR_GAP = 2
_BAR_RADIUS = 4
_GROUP_GAP = 24
_VALUE_GAP = 6
_TICK_LABEL_GAP = 18
_BOTTOM_PAD = 6
_SWATCH = 12
_LEGEND_ITEM_GAP = 24
_TEXT_HALF_HEIGHT = 4
_LABEL_CHAR_WIDTH = 7.2
_LEGEND_CHAR_WIDTH = 6.6
_LABEL_PAD = 16
_WHOLE_MIB_FROM = 10
_TITLE = "Database size, relative to plain SQLite"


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
            raw, "zstd per row", lambda layout: layout["kind"] == "zstd_per_row"
        ),
    )


def _series(theme: _Theme) -> tuple[_Series, ...]:
    return (
        _Series(_SHOWN_TIER.label, theme.smolqlite, lambda dataset: dataset.smolqlite_bytes),
        _Series("zstd per row", theme.zstd_per_row, lambda dataset: dataset.zstd_per_row_bytes),
    )


def _ratio(dataset: _Dataset, series: _Series) -> float:
    return series.bytes_of(dataset) / dataset.plain_bytes


def _scale(datasets: list[_Dataset], series: tuple[_Series, ...]) -> tuple[float, float]:
    largest = max(_ratio(dataset, s) for dataset in datasets for s in series)
    step = 0.25 if largest <= 1 else 0.5
    return max(1.0, math.ceil(largest / step) * step), step


def _num(value: float) -> str:
    return f"{value:.2f}".rstrip("0").rstrip(".")


def _mib(size_bytes: int) -> str:
    mib = size_bytes / _BYTES_PER_MIB
    return f"{mib:.0f} MiB" if mib >= _WHOLE_MIB_FROM else f"{mib:.1f} MiB"


def _percent(ratio: float) -> str:
    return f"{ratio * 100:.0f}%"


def _text(x: float, y: float, content: str, *, cls: str = "", anchor: str = "start") -> str:
    class_attr = f' class="{cls}"' if cls else ""
    anchor_attr = f' text-anchor="{anchor}"' if anchor != "start" else ""
    return f'<text x="{_num(x)}" y="{_num(y)}"{class_attr}{anchor_attr}>{escape(content)}</text>'


def _bar(x: float, y: float, width: float, color: str) -> str:
    radius = min(_BAR_RADIUS, width)
    end = x + width
    path = (
        f"M{_num(x)},{_num(y)}H{_num(end - radius)}"
        f"A{_num(radius)},{_num(radius)} 0 0 1 {_num(end)},{_num(y + radius)}"
        f"V{_num(y + _BAR_HEIGHT - radius)}"
        f"A{_num(radius)},{_num(radius)} 0 0 1 {_num(end - radius)},{_num(y + _BAR_HEIGHT)}"
        f"H{_num(x)}Z"
    )
    return f'<path d="{path}" fill="{color}"/>'


def _legend(series: tuple[_Series, ...]) -> Iterator[str]:
    x = 0.0
    for s in series:
        yield (
            f'<rect x="{_num(x)}" y="{_LEGEND_Y - _SWATCH / 2}" width="{_SWATCH}" '
            f'height="{_SWATCH}" rx="2" fill="{s.color}"/>'
        )
        label_x = x + _SWATCH + _VALUE_GAP
        yield _text(label_x, _LEGEND_Y + _TEXT_HALF_HEIGHT, s.label)
        x = label_x + len(s.label) * _LEGEND_CHAR_WIDTH + _LEGEND_ITEM_GAP


def _description(datasets: list[_Dataset], series: tuple[_Series, ...]) -> str:
    return " ".join(
        f"{dataset.title}: "
        + ", ".join(f"{s.label} {_percent(_ratio(dataset, s))}" for s in series)
        + f" of {_mib(dataset.plain_bytes)} in plain SQLite."
        for dataset in datasets
    )


@dataclass(frozen=True)
class _Frame:
    plot_left: float
    plot_width: float
    plot_bottom: float
    group_height: float
    scale: float
    step: float

    @property
    def height(self) -> float:
        return self.plot_bottom + _TICK_LABEL_GAP + _BOTTOM_PAD

    def x_of(self, ratio: float) -> float:
        return self.plot_left + ratio / self.scale * self.plot_width


def _frame(datasets: list[_Dataset], series: tuple[_Series, ...], sublabels: list[str]) -> _Frame:
    scale, step = _scale(datasets, series)
    label_chars = max(len(text) for text in [*sublabels, *(d.title for d in datasets)])
    plot_left = label_chars * _LABEL_CHAR_WIDTH + _LABEL_PAD
    group_height = len(series) * _BAR_HEIGHT + (len(series) - 1) * _BAR_GAP
    return _Frame(
        plot_left=plot_left,
        plot_width=_WIDTH - _PLOT_RIGHT_PAD - plot_left,
        plot_bottom=_PLOT_TOP + len(datasets) * (group_height + _GROUP_GAP),
        group_height=group_height,
        scale=scale,
        step=step,
    )


def _vertical(x: float, top: float, bottom: float, stroke: str, *, dashed: bool = False) -> str:
    style = 'stroke-width="1.5" stroke-dasharray="6 4"' if dashed else 'stroke-width="1"'
    return (
        f'<line x1="{_num(x)}" y1="{_num(top)}" x2="{_num(x)}" y2="{_num(bottom)}" '
        f'stroke="{stroke}" {style}/>'
    )


def _header(frame: _Frame, description: str, theme: _Theme) -> Iterator[str]:
    height = _num(frame.height)
    yield (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{_WIDTH}" height="{height}" '
        f'viewBox="0 0 {_WIDTH} {height}" role="img">'
    )
    yield f"<title>{escape(_TITLE)}</title>"
    yield f"<desc>{escape(description)}</desc>"
    yield "<style>"
    yield f"text{{font-family:{_FONT};font-size:12px;fill:{theme.text}}}"
    yield ".title{font-size:14px;font-weight:600}"
    yield ".name{font-weight:600}"
    yield f".muted{{fill:{theme.muted}}}"
    yield ".tick{font-variant-numeric:tabular-nums}"
    yield "</style>"
    yield _text(0, _TITLE_Y, _TITLE, cls="title")
    yield _text(0, _SUBTITLE_Y, "File size after VACUUM. Lower is better.", cls="muted")


def _axis(frame: _Frame, theme: _Theme) -> Iterator[str]:
    for tick in range(round(frame.scale / frame.step) + 1):
        ratio = tick * frame.step
        x = frame.x_of(ratio)
        yield _vertical(x, _PLOT_TOP, frame.plot_bottom, theme.grid)
        label_y = frame.plot_bottom + _TICK_LABEL_GAP
        yield _text(x, label_y, _percent(ratio), cls="muted tick", anchor="middle")


def _group(
    frame: _Frame, index: int, dataset: _Dataset, sublabel: str, series: tuple[_Series, ...]
) -> Iterator[str]:
    top = _PLOT_TOP + _GROUP_GAP / 2 + index * (frame.group_height + _GROUP_GAP)
    middle = top + frame.group_height / 2
    yield _text(0, middle - 3, dataset.title, cls="name")
    yield _text(0, middle + 13, sublabel, cls="muted")
    for position, s in enumerate(series):
        y = top + position * (_BAR_HEIGHT + _BAR_GAP)
        end = frame.x_of(_ratio(dataset, s))
        yield _bar(frame.plot_left, y, end - frame.plot_left, s.color)
        value_y = y + _BAR_HEIGHT / 2 + _TEXT_HALF_HEIGHT
        yield _text(end + _VALUE_GAP, value_y, _percent(_ratio(dataset, s)))


def _reference(frame: _Frame, theme: _Theme) -> Iterator[str]:
    x = frame.x_of(1.0)
    yield _vertical(x, _PLOT_TOP - 4, frame.plot_bottom, theme.muted, dashed=True)
    yield _text(x, _REFERENCE_LABEL_Y, "plain SQLite, 100%", cls="muted", anchor="middle")


def _render(datasets: list[_Dataset], theme: _Theme) -> str:
    series = _series(theme)
    sublabels = [f"{_mib(dataset.plain_bytes)} uncompressed" for dataset in datasets]
    frame = _frame(datasets, series, sublabels)
    parts = [
        *_header(frame, _description(datasets, series), theme),
        *_legend(series),
        *_axis(frame, theme),
        *(
            part
            for index, (dataset, sublabel) in enumerate(zip(datasets, sublabels, strict=True))
            for part in _group(frame, index, dataset, sublabel, series)
        ),
        *_reference(frame, theme),
        "</svg>",
    ]
    return "\n".join(parts) + "\n"


def main(argv: list[str] | None = None) -> int:
    """Write the chart for the storage report to stdout."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--theme", choices=sorted(_THEMES), required=True)
    parser.add_argument("report", type=Path, help="the JSON that `storage --json` writes")
    args = parser.parse_args(argv)

    try:
        datasets = [_dataset(raw) for raw in _read_report(args.report)["datasets"]]
    except ChartError as err:
        sys.stderr.write(f"chart: {err}\n")
        return 1

    sys.stdout.write(_render(datasets, _THEMES[args.theme]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
