"""Draw slide three's chart: how each design's storage scales as accelerators are added.

Writes bits-per-line.png: directory bits per line tracked against accelerator count
(4 CPUs with 1 to 16 accelerators) for a quarter-size directory, with the budget per
cached line as a dashed reference. The storage budget grows with the cached lines, so
"quarter size" is a quarter of line mode's full size at every accelerator count. A region
or sectored entry is counted as tracking all 16 of its lines, the best case for it. A
design above the reference cannot track every cached line; the further above, the smaller
the share it tracks. Also writes no-sectored-bits-per-line.png, the same chart on the
same axes without the sectored design.

Bits come from the storage formulas, not from a run. data.csv beside this file holds the
table sizes the accelerator sweep ran with at 1 to 8 accelerators (its 0.25 rows are
charted; its miss columns and 0.5 rows are not). calculated.csv holds the rows for 16
accelerators, and two-table dual's rows at every count, from the same formulas (its
source column says how). 16 is the most the prior-work SoCs have. The chart does not mark
which counts were simulated (1 to 8); the slide says so. Its y-axis is logarithmic: the
designs span 1 to 37 bits.

Dual's pool entry is one slot, which holds a region entry or a line entry. It is counted
as a region entry, which is how it runs on the sweep's `partitioned_reuse` workload
(under 0.1 region splits per 1,000 accesses); a slot holding a line entry costs the whole
slot for one line. The slot is as wide as the larger type, which at 16 accelerators is
the line entry, so the pool rises there. Two-table dual is counted by its region table's
entry.

sharing.csv and average.csv are not charted; they hold the simulated results that
notes.md quotes. Each PNG is the chart with a short title; the slide carries the
captions. From the repository root:

    PYTHONPATH= .venv/bin/python slides/slide_three/make_charts.py
"""

import csv
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

HERE = Path(__file__).parent

# Slide one's colours, markers and names. Two-table dual takes slide four's pale green and
# is drawn first, under the pool.
STYLE = {
    "line": ("Line", "#2a78d6", "o"),
    "region": ("Region", "#eb6834", "s"),
    "region_sectored": ("Sectored", "#6250d6", "D"),
    "dual": ("Dual (two tables)", "#8fd9bd", "v"),
    "dual_pool": ("Dual (pool)", "#1baf7a", "^"),
}
INK = "#1f1f1f"
GRID = "#d9d9d9"
LOG_TICKS = [1, 2, 5, 10, 20, 50]


def draw(out_name, rows, modes):
    """Bits per line tracked against accelerator count: one line per design in modes, and
    the budget per cached line as a dashed reference."""
    fig, ax = plt.subplots(figsize=(4.4, 3.7))
    counts = sorted({int(row["accelerators"]) for row in rows})
    budget = sorted({(int(row["accelerators"]), float(row["budget_bits_per_cached_line"]))
                     for row in rows})
    ax.plot([math.log2(count) for count, _ in budget], [value for _, value in budget],
            color="#4a4a4a", linestyle=(0, (4, 3)), linewidth=1.6, label="Budget", zorder=4)
    for mode in modes:
        name, color, marker = STYLE[mode]
        points = sorted((int(row["accelerators"]), float(row["bits_per_line_tracked"]))
                        for row in rows if row["mode"] == mode)
        # Doubling steps are evenly spaced.
        ax.plot([math.log2(count) for count, _ in points], [value for _, value in points],
                color=color, marker=marker, markersize=7, markeredgecolor="white",
                markeredgewidth=1.2, linewidth=2, label=name, clip_on=False)
    ax.set_yscale("log")
    ax.set_ylim(1, 65)
    ax.set_yticks(LOG_TICKS, [str(tick) for tick in LOG_TICKS])
    ax.minorticks_off()
    ax.set_xlim(-0.15, math.log2(counts[-1]) + 0.15)
    ax.set_xticks([math.log2(count) for count in counts], [str(count) for count in counts])
    ax.set_xlabel("Accelerators (with 4 CPUs)", color=INK)
    ax.set_ylabel("Bits per line tracked", color=INK)

    ax.grid(axis="y", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)
    ax.tick_params(colors=INK, length=0)
    # The names take two legend rows, so the plot gives up some height to them.
    ax.legend(loc="lower center", bbox_to_anchor=(0.42, 1.0), ncol=3, frameon=False,
              fontsize=10, handlelength=1.3, handletextpad=0.4, columnspacing=0.9,
              labelcolor=INK)
    fig.suptitle("Storage per line", x=0.565, y=0.985, color=INK, fontsize=13,
                 fontweight="bold")
    fig.subplots_adjust(left=0.2, right=0.93, bottom=0.16, top=0.73)
    fig.savefig(HERE / out_name, dpi=200, facecolor="white")
    plt.close(fig)


def read_rows(name):
    with open(HERE / name, newline="") as handle:
        return list(csv.DictReader(handle))


def main():
    plt.rcParams.update({"font.size": 12, "font.family": "DejaVu Sans"})
    rows = [row for row in read_rows("data.csv") if row["directory_size"] == "0.25"]
    rows += read_rows("calculated.csv")
    draw("bits-per-line.png", rows, list(STYLE))
    draw("no-sectored-bits-per-line.png", rows,
         [mode for mode in STYLE if mode != "region_sectored"])


if __name__ == "__main__":
    main()
