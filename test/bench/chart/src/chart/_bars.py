"""Horizontal bar charts as standalone SVG in GitHub's Primer colors."""

from __future__ import annotations

import math
from dataclasses import dataclass
from enum import Enum
from html import escape
from typing import TYPE_CHECKING

from chart._errors import ChartError

if TYPE_CHECKING:
    from collections.abc import Callable, Iterator, Mapping


class Hue(Enum):
    """A Primer data-visualization hue, resolved to a color per theme."""

    BLUE = "blue"
    TEAL = "teal"
    PURPLE = "purple"
    ORANGE = "orange"


class Scale(Enum):
    """How values map onto the plot.

    `LINEAR` bars grow from zero. `LOG` bars grow from the reference, so a bar's length is how
    many times larger or smaller than the reference its value is.
    """

    LINEAR = "linear"
    LOG = "log"


@dataclass(frozen=True)
class Theme:
    """The Primer tokens a chart draws with in one GitHub color mode."""

    text: str
    muted: str
    grid: str
    hues: Mapping[Hue, str]


@dataclass(frozen=True)
class Series:
    """One bar in every row, named in the legend when there is more than one."""

    label: str
    hue: Hue
    detail: str | None = None


@dataclass(frozen=True)
class Row:
    """A labeled group of bars, one value per series."""

    label: str
    values: tuple[float, ...]
    sublabel: str | None = None
    counts: tuple[int | None, ...] = ()


@dataclass(frozen=True)
class Chart:
    """Rows of bars measured against a dashed reference line, such as plain SQLite."""

    title: str
    subtitle: str
    description: str
    series: tuple[Series, ...]
    rows: tuple[Row, ...]
    scale: Scale
    reference: float
    reference_label: str
    format_value: Callable[[float], str]
    format_tick: Callable[[float], str]
    columns: tuple[str, str] | None = None


THEMES = {
    "light": Theme(
        text="#1f2328",
        muted="#59636e",
        grid="#d1d9e0b3",
        hues={
            Hue.BLUE: "#006edb",
            Hue.TEAL: "#008572",
            Hue.PURPLE: "#8250df",
            Hue.ORANGE: "#eb670f",
        },
    ),
    "dark": Theme(
        text="#f0f6fc",
        muted="#9198a1",
        grid="#3d444db3",
        hues={
            Hue.BLUE: "#0576ff",
            Hue.TEAL: "#26b5a0",
            Hue.PURPLE: "#aa83ff",
            Hue.ORANGE: "#df792c",
        },
    ),
}

_FONT = '-apple-system, BlinkMacSystemFont, "Segoe UI", "Noto Sans", Helvetica, Arial, sans-serif'
_WIDTH = 800
_TITLE_Y = 18
_SUBTITLE_Y = 38
_LEGEND_GAP = 28
_REFERENCE_LABEL_GAP = 36
_PLOT_TOP_GAP = 10
_PLOT_RIGHT_PAD = 48
_COUNT_WIDTH = 80
_VALUE_WIDTH = 64
_COUNT_X = _WIDTH - 3
_VALUE_X = _COUNT_X - _COUNT_WIDTH
_BAR_HEIGHT = 16
_BAR_GAP = 2
_BAR_RADIUS = 4
_GROUP_GAP = 24
_VALUE_GAP = 6
_TICK_LABEL_GAP = 18
_BOTTOM_PAD = 6
_SWATCH = 12
_TEXT_HALF_HEIGHT = 4
_NAME_RISE = 3
_LINE_HEIGHT = 16
_LABEL_CHAR_WIDTH = 7.2
_LABEL_PAD = 16
_MAX_LINEAR_INTERVALS = 4
_LINEAR_MANTISSAS = (1.0, 2.0, 2.5, 5.0)
_LOG_MANTISSAS = (1.0, 2.0, 5.0)
_MAX_LOG_TICKS = 10


@dataclass(frozen=True)
class _Axis:
    ticks: tuple[float, ...]
    origin: float
    fraction: Callable[[float], float]


@dataclass(frozen=True)
class _Frame:
    legend_height: int
    plot_left: float
    plot_right: float
    plot_bottom: float
    group_height: float
    axis: _Axis

    @property
    def reference_label_y(self) -> float:
        return _SUBTITLE_Y + self.legend_height + _REFERENCE_LABEL_GAP

    @property
    def plot_top(self) -> float:
        return self.reference_label_y + _PLOT_TOP_GAP

    @property
    def height(self) -> float:
        return self.plot_bottom + _TICK_LABEL_GAP + _BOTTOM_PAD

    def x_of(self, value: float) -> float:
        plot_width = self.plot_right - self.plot_left
        return self.plot_left + self.axis.fraction(value) * plot_width


def _num(value: float) -> str:
    return f"{value:.2f}".rstrip("0").rstrip(".")


def _text(x: float, y: float, content: str, *, cls: str = "", anchor: str = "start") -> str:
    class_attr = f' class="{cls}"' if cls else ""
    anchor_attr = f' text-anchor="{anchor}"' if anchor != "start" else ""
    return f'<text x="{_num(x)}" y="{_num(y)}"{class_attr}{anchor_attr}>{escape(content)}</text>'


def _vertical(x: float, top: float, bottom: float, stroke: str, *, dashed: bool = False) -> str:
    style = 'stroke-width="1.5" stroke-dasharray="6 4"' if dashed else 'stroke-width="1"'
    return (
        f'<line x1="{_num(x)}" y1="{_num(top)}" x2="{_num(x)}" y2="{_num(bottom)}" '
        f'stroke="{stroke}" {style}/>'
    )


def _bar(start: float, end: float, y: float, color: str) -> str:
    """Draw a bar from `start` to `end`, rounding only the end that marks the value."""
    direction = 1 if end >= start else -1
    radius = min(_BAR_RADIUS, abs(end - start))
    sweep = 1 if direction > 0 else 0
    shoulder = end - direction * radius
    path = (
        f"M{_num(start)},{_num(y)}H{_num(shoulder)}"
        f"A{_num(radius)},{_num(radius)} 0 0 {sweep} {_num(end)},{_num(y + radius)}"
        f"V{_num(y + _BAR_HEIGHT - radius)}"
        f"A{_num(radius)},{_num(radius)} 0 0 {sweep} {_num(shoulder)},{_num(y + _BAR_HEIGHT)}"
        f"H{_num(start)}Z"
    )
    return f'<path d="{path}" fill="{color}"/>'


def _linear_axis(values: list[float]) -> _Axis:
    largest = max(values)
    exponent = math.floor(math.log10(largest)) - 1
    steps = (
        mantissa * 10.0**power
        for power in range(exponent, exponent + 3)
        for mantissa in _LINEAR_MANTISSAS
    )
    step = next(step for step in steps if math.ceil(largest / step) <= _MAX_LINEAR_INTERVALS)
    intervals = math.ceil(largest / step)
    top = intervals * step
    return _Axis(
        ticks=tuple(tick * step for tick in range(intervals + 1)),
        origin=0.0,
        fraction=lambda value: value / top,
    )


def _log_ticks(low: float, high: float, mantissas: tuple[float, ...]) -> tuple[float, ...]:
    """Pick the run of `mantissas` times powers of ten that just covers `low` to `high`."""
    powers = range(math.floor(math.log10(low)), math.ceil(math.log10(high)) + 2)
    candidates = [mantissa * 10.0**power for power in powers for mantissa in mantissas]
    bottom = max(tick for tick in candidates if tick <= low)
    top = min(tick for tick in candidates if tick >= high and tick > bottom)
    return tuple(tick for tick in candidates if bottom <= tick <= top)


def _log_axis(values: list[float], reference: float) -> _Axis:
    low = min(values)
    if low <= 0:
        msg = f"a log scale cannot show {low}"
        raise ChartError(msg)
    high = max(values)
    ticks = _log_ticks(low, high, _LOG_MANTISSAS)
    if len(ticks) > _MAX_LOG_TICKS:
        ticks = _log_ticks(low, high, (1.0,))
    bottom = ticks[0]
    span = math.log(ticks[-1] / bottom)
    return _Axis(
        ticks=ticks,
        origin=reference,
        fraction=lambda value: math.log(value / bottom) / span,
    )


def _frame(chart: Chart) -> _Frame:
    values = [chart.reference, *(value for row in chart.rows for value in row.values)]
    axis = _log_axis(values, chart.reference) if chart.scale is Scale.LOG else _linear_axis(values)
    labels = [row.label for row in chart.rows] + [row.sublabel or "" for row in chart.rows]
    legend_height = _LEGEND_GAP if len(chart.series) > 1 else 0
    if legend_height and any(series.detail for series in chart.series):
        legend_height += _LINE_HEIGHT
    group_height = len(chart.series) * _BAR_HEIGHT + (len(chart.series) - 1) * _BAR_GAP
    plot_top = _SUBTITLE_Y + legend_height + _REFERENCE_LABEL_GAP + _PLOT_TOP_GAP
    return _Frame(
        legend_height=legend_height,
        plot_left=max(len(label) for label in labels) * _LABEL_CHAR_WIDTH + _LABEL_PAD,
        plot_right=_VALUE_X - _VALUE_WIDTH if chart.columns else _WIDTH - _PLOT_RIGHT_PAD,
        plot_bottom=plot_top + len(chart.rows) * (group_height + _GROUP_GAP),
        group_height=group_height,
        axis=axis,
    )


def _header(chart: Chart, frame: _Frame, theme: Theme) -> Iterator[str]:
    height = _num(frame.height)
    yield (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{_WIDTH}" height="{height}" '
        f'viewBox="0 0 {_WIDTH} {height}" role="img">'
    )
    yield f"<title>{escape(chart.title)}</title>"
    yield f"<desc>{escape(chart.description)}</desc>"
    yield "<style>"
    yield f"text{{font-family:{_FONT};font-size:12px;fill:{theme.text}}}"
    yield ".title{font-size:14px;font-weight:600}"
    yield ".name{font-weight:600}"
    yield f".muted{{fill:{theme.muted}}}"
    yield ".tick{font-variant-numeric:tabular-nums}"
    yield "</style>"
    yield _text(0, _TITLE_Y, chart.title, cls="title")
    yield _text(0, _SUBTITLE_Y, chart.subtitle, cls="muted")


def _legend(chart: Chart, frame: _Frame, theme: Theme) -> Iterator[str]:
    if not frame.legend_height:
        return
    y = _SUBTITLE_Y + _LEGEND_GAP
    for index, series in enumerate(chart.series):
        x = index * _WIDTH / len(chart.series)
        yield (
            f'<rect x="{_num(x)}" y="{_num(y - _SWATCH / 2)}" width="{_SWATCH}" '
            f'height="{_SWATCH}" rx="2" fill="{theme.hues[series.hue]}"/>'
        )
        label_x = x + _SWATCH + _VALUE_GAP
        yield _text(label_x, y + _TEXT_HALF_HEIGHT, series.label, cls="name")
        if series.detail:
            yield _text(label_x, y + _TEXT_HALF_HEIGHT + _LINE_HEIGHT, series.detail, cls="muted")


def _axis(chart: Chart, frame: _Frame, theme: Theme) -> Iterator[str]:
    if chart.columns:
        yield _text(_VALUE_X, frame.reference_label_y, chart.columns[0], cls="muted", anchor="end")
        yield _text(_COUNT_X, frame.reference_label_y, chart.columns[1], cls="muted", anchor="end")
    label_y = frame.plot_bottom + _TICK_LABEL_GAP
    for tick in frame.axis.ticks:
        x = frame.x_of(tick)
        yield _vertical(x, frame.plot_top, frame.plot_bottom, theme.grid)
        yield _text(x, label_y, chart.format_tick(tick), cls="muted tick", anchor="middle")


def _names(row: Row, middle: float) -> Iterator[str]:
    if row.sublabel is None:
        yield _text(0, middle + _TEXT_HALF_HEIGHT, row.label, cls="name")
        return
    name_y = middle - _NAME_RISE
    yield _text(0, name_y, row.label, cls="name")
    yield _text(0, name_y + _LINE_HEIGHT, row.sublabel, cls="muted")


def _group(chart: Chart, frame: _Frame, theme: Theme, index: int, row: Row) -> Iterator[str]:
    top = frame.plot_top + _GROUP_GAP / 2 + index * (frame.group_height + _GROUP_GAP)
    yield from _names(row, top + frame.group_height / 2)
    start = frame.x_of(frame.axis.origin)
    for position, (series, value) in enumerate(zip(chart.series, row.values, strict=True)):
        y = top + position * (_BAR_HEIGHT + _BAR_GAP)
        end = frame.x_of(value)
        yield _bar(start, end, y, theme.hues[series.hue])
        value_y = y + _BAR_HEIGHT / 2 + _TEXT_HALF_HEIGHT
        label = chart.format_value(value)
        if chart.columns:
            yield _text(_VALUE_X, value_y, label, cls="tick", anchor="end")
            count = row.counts[position]
            yield _text(
                _COUNT_X,
                value_y,
                f"{count:,}" if count is not None else "—",
                cls="muted tick",
                anchor="end",
            )
        elif end >= start:
            yield _text(end + _VALUE_GAP, value_y, label)
        else:
            yield _text(end - _VALUE_GAP, value_y, label, anchor="end")


def _reference(chart: Chart, frame: _Frame, theme: Theme) -> Iterator[str]:
    x = frame.x_of(chart.reference)
    yield _vertical(x, frame.plot_top - 4, frame.plot_bottom, theme.muted, dashed=True)
    yield _text(x, frame.reference_label_y, chart.reference_label, cls="muted", anchor="middle")


def render(chart: Chart, theme: Theme) -> str:
    """Draw `chart` as a standalone SVG document."""
    frame = _frame(chart)
    parts = [
        *_header(chart, frame, theme),
        *_legend(chart, frame, theme),
        *_axis(chart, frame, theme),
        *(
            part
            for index, row in enumerate(chart.rows)
            for part in _group(chart, frame, theme, index, row)
        ),
        *_reference(chart, frame, theme),
        "</svg>",
    ]
    return "\n".join(parts) + "\n"
