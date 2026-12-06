"""Draw slide one's charts: total misses against directory size, one chart per workload.

Reads data-grid.csv beside this file (eight sizes from 2x to 0.125x; medians over 3 seeds,
copied from the saved model runs named in its source column; model only, synthetic traces)
and writes <workload>-grid.png for each workload in it, and no-sectored-<workload>-grid.png,
the same chart on the same axes without the sectored design.

Each PNG is the chart with a short title; the slide carries the captions. From the
repository root:

    PYTHONPATH= .venv/bin/python slides/slide_one/make_charts.py
"""

import csv
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.ticker import MaxNLocator  # noqa: E402

HERE = Path(__file__).parent

# Each design at its best single setting. "Dual" is dual_pool, the shared-pool form (the
# slide says so in words); the chart gives it dual's colour. Region's buffer changes
# lookups, not misses, so plain region stands for it. Colours and markers are those of
# presentation/make_figures.py, so every slide matches.
STYLE = {
    "line": ("Line", "#2a78d6", "o"),
    "region": ("Region", "#eb6834", "s"),
    "region_sectored": ("Sectored", "#6250d6", "D"),
    "dual_pool": ("Dual", "#1baf7a", "^"),
}
TITLES = {
    "sparse_gather": "Table lookup offload",
    "embed_zipf_dlrm": "Embedding table",
    "read_shared": "Shared read-mostly table",
}
# Sizes that get a tick label; the grid's in-between sizes are drawn without one.
LABELLED = [2, 1, 0.5, 0.25, 0.125]

# True starts every y-axis at zero. False zooms in on the range of the data, which makes
# the gaps between designs readable but exaggerates their size relative to the total.
ZERO_BASELINE = False

INK = "#1f1f1f"
GRID = "#d9d9d9"


def position(size):
    """Halvings below 1x, so equal steps on the axis are equal ratios of directory size."""
    return -math.log2(size)


def draw(out_name, title, medians, modes):
    """One line per design in modes. The y-axis covers every design in medians, so a
    chart that leaves a design out keeps the axes of the one that has it."""
    sizes = sorted(next(iter(medians.values())), reverse=True)
    fig, ax = plt.subplots(figsize=(4.4, 3.7))
    for mode in modes:
        name, color, marker = STYLE[mode]
        ax.plot([position(size) for size in sizes], [medians[mode][size] for size in sizes],
                color=color, marker=marker, markersize=7, markeredgecolor="white", markeredgewidth=1.2, linewidth=2, label=name,
                clip_on=False)

    values = [value for by_size in medians.values() for value in by_size.values()]
    low, high = min(values), max(values)
    pad = 0.12 * (high - low)
    ax.set_ylim(0 if ZERO_BASELINE else low - pad, high + pad)
    ax.set_xlim(position(sizes[0]) - 0.15, position(sizes[-1]) + 0.15)
    ticks = [size for size in LABELLED if sizes[-1] <= size <= sizes[0]]
    ax.set_xticks([position(size) for size in ticks], [f"{size:g}×" for size in ticks])
    ax.set_xlabel("Directory size", color=INK)
    ax.set_ylabel("Total misses per 1,000 accesses", color=INK)

    ax.grid(axis="y", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)
    ax.tick_params(colors=INK, length=0)
    # Four names are wider than the plot, so they start further left; fewer sit centred.
    ax.legend(loc="lower center", bbox_to_anchor=(0.42 if len(modes) == 4 else 0.5, 1.0),
              ncol=4, frameon=False,
              fontsize=11, handlelength=1.3, handletextpad=0.4, columnspacing=0.9,
              labelcolor=INK)

    # Whole-number ticks and fixed margins keep the PNGs the same size, so they line up
    # side by side.
    ax.yaxis.set_major_locator(MaxNLocator(nbins=6, integer=True))
    fig.suptitle(title, x=0.565, y=0.985, color=INK, fontsize=13, fontweight="bold")
    fig.subplots_adjust(left=0.2, right=0.93, bottom=0.16, top=0.8)
    fig.savefig(HERE / out_name, dpi=200, facecolor="white")
    plt.close(fig)


def main():
    plt.rcParams.update({"font.size": 12, "font.family": "DejaVu Sans"})
    medians = {}
    with open(HERE / "data-grid.csv", newline="") as handle:
        for row in csv.DictReader(handle):
            by_mode = medians.setdefault(row["workload"], {})
            by_mode.setdefault(row["mode"], {})[float(row["directory_size"])] = float(
                row["total_misses_per_1k_median"])
    without_sectored = [mode for mode in STYLE if mode != "region_sectored"]
    for workload, by_mode in medians.items():
        draw(f"{workload}-grid.png", TITLES[workload], by_mode, list(STYLE))
        draw(f"no-sectored-{workload}-grid.png", TITLES[workload], by_mode, without_sectored)


if __name__ == "__main__":
    main()
