"""Draw slide four's charts: what each directory design costs in synthesized hardware.

Reads data.csv beside this file, copied from the saved synthesis summaries named in its
source column: Genus on SkyWater 130 nm, post-synthesis with no place-and-route, the
directory alone at the main system's sizes, tables as memory macros whose area and timing
are estimates from a memory modelling tool. Writes:

- logic-area.png: logic cell area, from the 20 ns run. The designs are not sized to an
  equal storage budget, so total area (in data.csv) is not charted.
- lookup-path.png: the slowest path from a memory macro to the first register after it,
  from the 2 ns run, which no design meets.

Each PNG is the chart with a short title; the slide carries the captions. From the
repository root:

    PYTHONPATH= .venv/bin/python slides/slide_four/make_charts.py
"""

import csv
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

HERE = Path(__file__).parent

# Slide one's colours; two-table dual takes the pale green slide two gives it.
DESIGNS = {
    "line": ("Line", "#2a78d6"),
    "region": ("Region", "#eb6834"),
    "dual": ("Dual\n(two tables)", "#8fd9bd"),
    "dual_pool": ("Dual\n(pool)", "#1baf7a"),
}
INK = "#1f1f1f"
GRID = "#d9d9d9"


def draw(out_name, title, rows, value, y_label):
    """One bar per design from zero, labelled with its ratio to line; the axis gives the value."""
    rows = sorted(rows, key=lambda row: list(DESIGNS).index(row["design"]))
    heights = [value(row) for row in rows]
    line_height = heights[0]
    fig, ax = plt.subplots(figsize=(4.9, 3.7))
    colors = [DESIGNS[row["design"]][1] for row in rows]
    bars = ax.bar(range(len(rows)), heights, width=0.7, color=colors)
    ax.bar_label(bars, labels=[f"{height / line_height:.1f}×" for height in heights],
                 padding=3, fontsize=11, color=INK)
    ax.set_xticks(range(len(rows)), [DESIGNS[row["design"]][0] for row in rows])
    ax.set_ylabel(y_label, color=INK)
    ax.margins(y=0.1)
    ax.grid(axis="y", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)
    ax.tick_params(colors=INK, length=0)
    ax.set_title(title, color=INK, fontsize=13, fontweight="bold", pad=10)
    fig.subplots_adjust(left=0.185, right=0.97, bottom=0.17, top=0.89)
    fig.savefig(HERE / out_name, dpi=200, facecolor="white")
    plt.close(fig)


def main():
    plt.rcParams.update({"font.size": 12, "font.family": "DejaVu Sans"})
    with open(HERE / "data.csv", newline="") as handle:
        rows = list(csv.DictReader(handle))
    draw("logic-area.png", "Control logic area", rows,
         lambda row: float(row["logic_area_um2"]) / 1000, "Logic area (thousand µm²)")
    draw("lookup-path.png", "Directory lookup path", rows,
         lambda row: float(row["lookup_path_ns"]), "Lookup path (ns)")


if __name__ == "__main__":
    main()
