"""Draw slide two's charts: what one feature does for each coarse design.

Reads the two CSVs beside this file (medians over seeds, copied from the saved model runs
named in their source column; model only, synthetic traces) and writes:

- buffer-lookups.png: every directory lookup, region mode without and with 16-entry
  buffers, at full directory size (buffer.csv, 5 seeds), on slide one's three workloads;
  `embed_zipf_dlrm` is its real-lookup embedding table
- victim-sparse_gather.png: total misses against directory size, sectored region with and
  without the fewest-lines victim choice (by-size.csv, eight sizes, 3 seeds)
- dual-sparse_gather.png: directory lookups on misses against directory size for
  two-table dual, dual with the shared pool, and the pool with the owner bypass and its
  resync, whose bypass tables come out of the budget

The CSVs hold more than is charted: the other two workloads (by-size.csv's `embed_zipf`
is the synthetic Zipf embedding table, not slide one's), two-table dual with the bypass,
1,024-entry buffers, every lookup, messages and the modeled latency of
scripts/latency_estimate.py. Each PNG is
the chart with a short title; the slide carries the captions. From the repository root:

    PYTHONPATH= .venv/bin/python slides/slide_two/make_charts.py
"""

import csv
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.ticker import MaxNLocator  # noqa: E402

HERE = Path(__file__).parent

# Slide one's colours. A feature's "with" and "without" share the design's hue.
REGION_ORANGE, REGION_PALE = "#eb6834", "#f6b99b"
SECTORED_PURPLE, SECTORED_PALE = "#6250d6", "#bdb5ee"
DUAL_GREEN, DUAL_PALE, DUAL_DARK = "#1baf7a", "#b5e6d3", "#0b5c40"
INK = "#1f1f1f"
GRID = "#d9d9d9"

WORKLOADS = {
    "sparse_gather": "Table lookup\noffload",
    "embed_zipf_dlrm": "Embedding\ntable",
    "read_shared": "Shared read-\nmostly table",
}
LABELLED_SIZES = [2, 1, 0.5, 0.25, 0.125]

MISSES = ("total_misses_per_1k_median", "Total misses per 1,000 accesses")
LOOKUPS_ON_MISSES = ("lookups_on_misses_per_1k_median", "Lookups on misses per 1,000 accesses")

# Charts against directory size:
# (file prefix, workload, (column, y label), [(mode, legend name, colour, marker)]).
SIZE_CHARTS = [
    ("victim", "sparse_gather", MISSES,
     [("region_sectored", "Sectored", SECTORED_PALE, "D"),
      ("region_sectored_fewest_lines", "Fewest-lines victim", SECTORED_PURPLE, "D")]),
    ("dual", "sparse_gather", LOOKUPS_ON_MISSES,
     [("dual", "Two tables", DUAL_PALE, "v"),
      ("dual_pool", "Shared pool", DUAL_GREEN, "^"),
      ("dual_pool_bypass_resync_charged", "Pool + bypass", DUAL_DARK, "o")]),
]
BUFFER_BARS = [("region", "Region", REGION_ORANGE),
               ("region_buffer", "Region + buffer", REGION_PALE)]


def read_rows(name):
    with open(HERE / name, newline="") as handle:
        return list(csv.DictReader(handle))


def title_of(workload):
    return WORKLOADS[workload].replace("-\n", "-").replace("\n", " ")


def finish(fig, ax, out_name, title):
    # Centred over the plot area, above the legend.
    plot = ax.get_position()
    fig.suptitle(title, x=(plot.x0 + plot.x1) / 2, y=0.985, color=INK, fontsize=13,
                 fontweight="bold")
    ax.grid(axis="y", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)
    ax.tick_params(colors=INK, length=0)
    # All the names on one row.
    names = len(ax.get_legend_handles_labels()[0])
    ax.legend(loc="lower center", bbox_to_anchor=(0.5, 1.0), ncol=names, frameon=False,
              fontsize=11 if names < 3 else 10, handlelength=1.3, handletextpad=0.5,
              columnspacing=1.2 if names < 3 else 0.9, labelcolor=INK)
    fig.savefig(HERE / out_name, dpi=200, facecolor="white")
    plt.close(fig)


def draw_sizes(out_name, title, rows, measure, series):
    """One measure (column, y label) against directory size for one workload's rows."""
    column, y_label = measure
    fig, ax = plt.subplots(figsize=(4.4, 3.7))
    values = []
    for mode, name, color, marker in series:
        points = sorted((-math.log2(float(row["directory_size"])), float(row[column]))
                        for row in rows if row["mode"] == mode)
        ax.plot([x for x, _ in points], [y for _, y in points], color=color, marker=marker,
                markersize=7, markeredgecolor="white", markeredgewidth=1.2, linewidth=2,
                label=name, clip_on=False)
        values += [y for _, y in points]
    # Zoomed on the data range, as slide one's charts are.
    pad = 0.12 * (max(values) - min(values))
    ax.set_ylim(min(values) - pad, max(values) + pad)
    ax.set_xlim(-1.15, 3.15)
    ax.set_xticks([-math.log2(size) for size in LABELLED_SIZES],
                  [f"{size:g}×" for size in LABELLED_SIZES])
    ax.set_xlabel("Directory size", color=INK)
    ax.set_ylabel(y_label, color=INK)
    ax.yaxis.set_major_locator(MaxNLocator(nbins=6, integer=True))
    fig.subplots_adjust(left=0.2, right=0.93, bottom=0.16, top=0.8)
    finish(fig, ax, out_name, title)


def draw_buffer_lookups(rows):
    """Grouped bars from zero: one group per workload, region without and with the buffer."""
    fig, ax = plt.subplots(figsize=(5.6, 3.7))
    width = 0.8 / len(BUFFER_BARS)
    for index, (mode, name, color) in enumerate(BUFFER_BARS):
        heights = [next(float(row["directory_lookups_per_1k_median"]) for row in rows
                        if row["workload"] == workload and row["mode"] == mode)
                   for workload in WORKLOADS]
        offsets = [group + (index - (len(BUFFER_BARS) - 1) / 2) * width
                   for group in range(len(WORKLOADS))]
        bars = ax.bar(offsets, heights, width=width * 0.92, color=color, label=name)
        ax.bar_label(bars, fmt="%.0f", padding=2, fontsize=9, color=INK)
    ax.set_xticks(range(len(WORKLOADS)), list(WORKLOADS.values()))
    ax.set_ylabel("Directory lookups per 1,000 accesses", color=INK)
    ax.margins(y=0.08)
    fig.subplots_adjust(left=0.16, right=0.97, bottom=0.17, top=0.8)
    finish(fig, ax, "buffer-lookups.png", "Region buffer: lookups")


def main():
    plt.rcParams.update({"font.size": 12, "font.family": "DejaVu Sans"})
    by_size = read_rows("by-size.csv")
    for prefix, workload, measure, series in SIZE_CHARTS:
        draw_sizes(f"{prefix}-{workload}.png", title_of(workload),
                   [row for row in by_size if row["workload"] == workload], measure, series)
    draw_buffer_lookups([row for row in read_rows("buffer.csv")
                         if row["buffer_entries"] in ("0", "16")])


if __name__ == "__main__":
    main()
