"""Draw the report's data figures and write its data tables from the saved results.

From the repository root:

    PYTHONPATH= .venv/bin/python report/make_figures.py

Reads only files inside the repository: results/report/ (saved model runs, small copies of
them, and hand-transcribed synthesis and prior-work numbers, each folder with a SOURCE.txt or
an experiment.yml) and slides/slide_three/ (calculated bits per line). Writes report/figures/
(vector PDF, plus a 200 dpi PNG preview) and report/tables/tab-*.tex. report/README.md says
what each figure and table shows, with its caption draft.

Two inputs are still being produced. When results/report/storage-grid/summary.csv (4 workloads,
5 modes, 8 budgets) and results/report/line-x2/summary.csv (line at budget x2, every workload)
exist, the figures and the crossing table use them on the next run with no code change. Until
then the script falls back to older results and prints each fallback in use.

Every count is the median over seeds of total misses (data plus permission misses) per 1,000
READ and WRITE records, from `cache_misses.total_per_1k_median`. Model only, synthetic traces
unless a table says real traces.
"""

import csv
import functools
import math
import statistics
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.lines import Line2D  # noqa: E402
from matplotlib.patches import Patch  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
RESULTS = ROOT / "results" / "report"
BITS_PER_LINE = RESULTS / "bits-per-line"
FIGURES = ROOT / "report" / "figures"
TABLES = ROOT / "report" / "tables"

# New runs, in progress. Each is used as soon as the file exists.
STORAGE_GRID_NEW = RESULTS / "storage-grid" / "summary.csv"
LINE_X2_NEW = RESULTS / "line-x2" / "summary.csv"
# What exists today.
STORAGE_GRID_OLD = RESULTS / "storage-grid-all" / "summary.csv"
D2_OPTIONS = RESULTS / "d2-options-s10" / "summary.csv"
HEADLINE = RESULTS / "headline" / "summary.csv"
HEADLINE_V2 = RESULTS / "headline-v2" / "summary.csv"
BATCH2 = RESULTS / "batch2-headline" / "summary.csv"
BATCH2_SEED1 = RESULTS / "batch2-headline-s1" / "summary.csv"
SOFTWARE_CELLS = RESULTS / "batch2-headline" / "software-baseline-cells.csv"
FINAL_WORKLOADS = RESULTS / "final-workloads" / "summary.csv"
AREA_EQUAL_BITS = RESULTS / "synthesis" / "area-equal-bits.csv"
DESIGN_COST = RESULTS / "synthesis" / "design-cost.csv"
PRIOR_WORK = RESULTS / "prior-work" / "prior-work.csv"
REUSE_SWEEP = RESULTS / "reuse-sweep" / "summary.csv"
REUSE_ENTRIES = RESULTS / "reuse-sweep" / "entries.csv"
REUSE_FOOTPRINT = RESULTS / "reuse-sweep" / "footprint.csv"

ONE_COLUMN = 3.33
TWO_COLUMNS = 7.0
TOTAL_MISSES = "cache_misses.total_per_1k"
WITHIN = 1.05  # the 5% tie margin of docs/metrics.md, "Winner rule"
GRID_BUDGETS = 8  # budgets of the full storage grid, x2 to x0.125

# Colours follow the palette and roles of the figures4papers style guide
# (github.com/ChenLiu-1996/figures4papers, CC BY-NC 4.0): the two blues for the two
# dual-grain forms, its strong red for the line baseline, a neutral gray for the region
# baseline and its teal for sectored. Markers and dash patterns differ per design so the
# lines stay apart in grayscale.
MODES = ["line", "region", "region_sectored", "dual", "dual_pool"]
STYLE = {
    "line": {"label": "Line", "color": "#B64342", "marker": "o", "linestyle": "-"},
    "region": {"label": "Region", "color": "#4D4D4D", "marker": "s", "linestyle": "--"},
    "region_sectored": {"label": "Sectored", "color": "#42949E", "marker": "D", "linestyle": ":"},
    "dual": {"label": "Dual (two tables)", "color": "#3775BA", "marker": "v",
             "linestyle": "-."},
    "dual_pool": {"label": "Dual (pool)", "color": "#0F4D92", "marker": "^",
                  "linestyle": (0, (6, 1.5, 1.5, 1.5, 1.5, 1.5))},
}
MARKER_SIZE = {"line": 4.4, "region": 4.0, "region_sectored": 3.6, "dual": 4.0, "dual_pool": 3.8}
INK = "#1f1f1f"
GRID = "#d9d9d9"
LINE_WIDTH = 1.3
AXIS_WIDTH = 1.1  # the style guide's ratio of axis weight to text size, at 7 pt text

STORAGE_WORKLOADS = ["partitioned_reuse", "bulk_shared", "read_shared", "sparse_gather"]
# The 13 workloads: the eight of `headline`, then the five of `headline-v2`.
WORKLOADS_HEADLINE = ["bulk_shared", "read_shared", "sparse_gather", "random", "handoff", "gemm",
                      "llm_decode", "flag_queue"]
WORKLOADS_V2 = ["partitioned_reuse", "agentic_colocate", "llm_serve_paged", "taskq_steal",
                "embed_zipf"]
# The seven workloads with a software run, in order of break-even k*, smallest first.
SOFTWARE_WORKLOADS = ["flag_queue", "handoff", "gemm", "llm_decode", "bulk_shared",
                      "sparse_gather", "read_shared"]
# The real-program traces of final-workloads, in the experiment's order.
REAL_TRACES = {
    "hash_index": ["ycsbc-64k-s1", "ycsbc-64k-s2", "ycsbc-64k-s3", "ycsbb-64k-s1",
                   "ycsbb-64k-s2", "ycsbb-64k-s3", "put1-64k-s1", "ycsbc-128k-s1",
                   "ycsbb-128k-s1"],
    "stencil_tiles": ["w32", "w32-unpadded", "w8"],
}
BUDGETS = [("x1", 1.0), ("x0.5", 0.5), ("x0.25", 0.25)]

notes = []  # fallbacks and caveats, printed at the end of the run


def note(text):
    if text not in notes:
        notes.append(text)


def short(workload):
    return workload.removesuffix("-headline")


@functools.cache
def summary(path):
    """Rows of one summary.csv by (workload, mode, budget factor); {} if the file is absent.

    Each row has the total-miss median with its 95% interval, tracking bits and the seed
    count; every column is also kept as a string in "raw". Rows without a budget (software)
    have factor None. Only the exclusive read grant is run, so no grant is compared."""
    if not path.exists():
        return {}
    rows = {}
    with open(path, newline="") as handle:
        for raw in csv.DictReader(handle):
            assert raw["read_grant"] in ("exclusive", ""), (path, raw["read_grant"])
            factor = round(float(raw["budget_factor"]), 4) if raw["budget_factor"] else None
            key = (short(raw["workload"]), raw["mode"], factor)
            assert key not in rows, f"{path}: duplicate row {key}"
            rows[key] = {
                "misses": float(raw[f"{TOTAL_MISSES}_median"]),
                "bits": float(raw["tracking_bits"]) if raw["tracking_bits"] else None,
                "raw": raw,
            }
    return rows


def number(row, column):
    """A column of a summary row as a float; a blank or missing column is 0 (a counter the
    mode, or the older file, does not have)."""
    return float(row["raw"].get(column) or 0.0)


def read_data_rows(path):
    """The data rows of a hand-written CSV whose first line is a # comment."""
    with open(path, newline="") as handle:
        return list(csv.DictReader(line for line in handle if not line.startswith("#")))


def line_x1_bits():
    return summary(HEADLINE)[("bulk_shared", "line", 1.0)]["bits"]


# ---------------------------------------------------------------- storage curves

STORAGE_SOURCES = [("storage-grid", STORAGE_GRID_NEW), ("storage-grid-all", STORAGE_GRID_OLD),
                   ("d2-options-s10", D2_OPTIONS), ("headline", HEADLINE),
                   ("headline-v2", HEADLINE_V2)]


def storage_curve(workload, mode):
    """[(factor, tracking bits, median misses)] from the largest budget down, for one
    workload and mode, from the first source that has them."""
    for name, path in STORAGE_SOURCES:
        points = [(factor, row["bits"], row["misses"])
                  for (w, m, factor), row in summary(path).items()
                  if w == workload and m == mode and factor is not None]
        if points:
            if len(points) < GRID_BUDGETS:
                note(f"{workload} {STYLE[mode]['label']}: only {len(points)} budgets, from {name}")
            return sorted(points, reverse=True)
    raise KeyError(f"no storage data for {workload} {mode}")


def reference_misses(workload):
    """(misses, description, is a stand-in) of line at budget x2, the zero of excess misses.

    A grid's own x2 row comes first: it has the same seeds as the curves it is
    subtracted from. The line-x2 set has other seed counts."""
    for name, path in (("storage-grid", STORAGE_GRID_NEW), ("storage-grid-all", STORAGE_GRID_OLD),
                       ("line-x2", LINE_X2_NEW)):
        row = summary(path).get((workload, "line", 2.0))
        if row:
            return row["misses"], f"line at x2 ({name})", False
    for name, path in STORAGE_SOURCES[2:]:
        row = summary(path).get((workload, "line", 1.0))
        if row:
            note(f"{workload}: no line at x2 yet; line at x1 ({name}) is the zero of excess "
                 "misses")
            return row["misses"], f"line at x1 ({name}), standing in for line at x2", True
    raise KeyError(workload)


def crossing(points, reference):
    """Where a mode comes within 5% of the reference.

    Docs/metrics.md's smallest-sufficient-budget rule: the smallest budget from which every
    larger budget passes. Returns (index into points or None, whether a smaller budget
    passes again after the first failing one)."""
    passing = [misses <= WITHIN * reference for _, _, misses in points]
    index = None
    for i, ok in enumerate(passing):
        if not ok:
            break
        index = i
    first_failing = 0 if index is None else index + 1
    return index, any(passing[first_failing + 1:])


def style_axes(ax):
    """Open axes with dark spines and no grid, as in the figures4papers style guide."""
    ax.grid(False)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(INK)
    ax.tick_params(colors=INK, length=2.5, width=AXIS_WIDTH, pad=1.5)


def set_excess_limits(ax, largest):
    """Set the vertical range of an excess-miss panel by hand: zero near the bottom."""
    ax.set_ylim(-0.05 * largest, 1.08 * largest)


def panel_title(ax, workload, dagger=False):
    ax.set_title(workload + (" †" if dagger else ""), fontsize=7, color=INK, loc="left",
                 pad=2)


def save(fig, name):
    FIGURES.mkdir(parents=True, exist_ok=True)
    fig.savefig(FIGURES / f"{name}.pdf")
    fig.savefig(FIGURES / f"{name}.png", dpi=300)
    plt.close(fig)


def mode_handles(modes=MODES):
    return [Line2D([], [], color=STYLE[m]["color"], marker=STYLE[m]["marker"],
                   linestyle=STYLE[m]["linestyle"], markersize=MARKER_SIZE[m] + 0.5,
                   markeredgecolor="white", markeredgewidth=0.3, label=STYLE[m]["label"])
            for m in modes]


def plot_mode(ax, mode, xs, ys, size_extra=0.0):
    style = STYLE[mode]
    ax.plot(xs, ys, color=style["color"], marker=style["marker"], linestyle=style["linestyle"],
            linewidth=LINE_WIDTH, markersize=MARKER_SIZE[mode] + size_extra, markeredgecolor="white",
            markeredgewidth=0.3, clip_on=False)


# ---------------------------------------------------------------- figure 1

def fig_storage_misses():
    """Excess misses against tracking bits, four workloads, five designs."""
    fig, axes = plt.subplots(1, 4, figsize=(TWO_COLUMNS, 2.3), layout="constrained")
    x1_bits = line_x1_bits()
    for ax, workload in zip(axes, STORAGE_WORKLOADS):
        reference, _, stand_in = reference_misses(workload)
        coarse = stand_in
        largest = 0.0
        for mode in MODES:
            points = storage_curve(workload, mode)
            coarse = coarse or len(points) < GRID_BUDGETS
            xs = [bits / x1_bits for _, bits, _ in points]
            excess = [misses - reference for _, _, misses in points]
            largest = max(largest, *excess)
            plot_mode(ax, mode, xs, excess)
        ax.axhline(0, color="#555555", linewidth=0.5, zorder=1)
        set_excess_limits(ax, largest)
        ax.set_xscale("log", base=2)
        ax.set_xticks([0.125, 0.25, 0.5, 1, 2], ["0.125", "0.25", "0.5", "1", "2"])
        ax.minorticks_off()
        ax.set_xlim(0.1, 2.5)
        style_axes(ax)
        panel_title(ax, workload, coarse)
    axes[0].set_ylabel("Excess misses per 1,000 operations", color=INK)
    fig.supxlabel("Tracking bits, relative to a line directory with one entry per cached line",
                  fontsize=7, color=INK)
    fig.legend(handles=mode_handles(), loc="outside upper center", ncol=5, frameon=False,
               handlelength=2.6, columnspacing=1.2, handletextpad=0.4)
    save(fig, "fig-storage-misses")


def crossing_cell(workload, mode):
    """(cell text, comment) of the storage-crossing table for one workload and mode."""
    reference, _, _ = reference_misses(workload)
    points = storage_curve(workload, mode)
    index, passes_again = crossing(points, reference)
    dagger = "$^\\dagger$" if len(points) < GRID_BUDGETS else ""
    comment = ""
    if passes_again:
        comment = f"% {workload} {STYLE[mode]['label']}: passes again below a failing budget"
    if index is None:
        return ("none" if points[0][0] >= 2 else "$>$1") + dagger, comment
    ratio = points[index][1] / line_x1_bits()
    prefix = "$\\le$" if index == len(points) - 1 else ""
    return f"{prefix}{ratio:.2f}{dagger}", comment


def table_storage_crossing():
    """Per workload and mode, the smallest budget within 5% of line at x2."""
    rows = []
    comments = []
    for workload in STORAGE_WORKLOADS:
        comments.append(f"% {workload}: zero is {reference_misses(workload)[1]}")
        cells = []
        for mode in MODES:
            text, comment = crossing_cell(workload, mode)
            cells.append(text)
            if comment:
                comments.append(comment)
        rows.append(f"{tex_name(workload)} & " + " & ".join(cells) + r" \\")
    check_columns(rows, 5, "tab-storage-crossing")
    header = (r"Workload & Line & Region & Sectored & \shortstack{Dual\\(two tables)} & "
              r"\shortstack{Dual\\(pool)} \\")
    write_table("tab-storage-crossing", "lccccc", header, [rows], comments, tabcolsep="2pt")


# ---------------------------------------------------------------- figure 2

CAUSE_GROUPS = [
    ("Cold or own-cache replacement",
     ["data_miss_causes.cold", "data_miss_causes.cache_replacement"], "#d6d6d6", ""),
    ("True sharing",
     ["data_miss_causes.coherence", "permission_miss_causes.coherence",
      "permission_miss_causes.sharer_present"], "#6e6e6e", "////"),
    ("False invalidation",
     ["data_miss_causes.false_invalidation", "permission_miss_causes.collateral_downgrade",
      "permission_miss_causes.region_sharer"], "#e0b040", "xxxx"),
    ("Directory replacement",
     ["data_miss_causes.directory_replacement", "data_miss_causes.split_replacement"],
     "#9c3a22", "...."),
]
# Causes no workload here has. A nonzero value would need its own group, so it stops the run.
CAUSES_UNUSED = ["data_miss_causes.software", "data_miss_causes.self_invalidation",
                 "data_miss_causes.mode_switch", "permission_miss_causes.shared_grant"]


def headline_row(workload, mode, factor):
    path = HEADLINE_V2 if workload in WORKLOADS_V2 else HEADLINE
    return summary(path)[(workload, mode, factor)]


def fig_miss_causes():
    """Stacked misses by cause, four workloads at x0.5, five designs (model-only counters)."""
    fig, axes = plt.subplots(4, 1, figsize=(ONE_COLUMN, 4.3), layout="constrained")
    worst = 0.0
    for ax, workload in zip(axes, STORAGE_WORKLOADS):
        longest = 0.0
        for y, mode in enumerate(MODES):
            row = headline_row(workload, mode, 0.5)
            for column in CAUSES_UNUSED:
                assert number(row, column + "_per_1k_median") == 0, (workload, mode, column)
            left = 0.0
            for _, columns, color, hatch in CAUSE_GROUPS:
                width = sum(number(row, c + "_per_1k_median") for c in columns)
                ax.barh(y, width, left=left, height=0.68, color=color, hatch=hatch,
                        edgecolor="white", linewidth=0.3)
                left += width
            worst = max(worst, abs(left - row["misses"]))
            ax.text(left, y, f" {row['misses']:.1f}", va="center", fontsize=7, color=INK)
            longest = max(longest, left)
        ax.set_xlim(0, longest * 1.22)
        ax.set_ylim(len(MODES) - 0.4, -0.6)
        ax.set_yticks(range(len(MODES)), [STYLE[m]["label"] for m in MODES])
        style_axes(ax)
        ax.grid(axis="y", visible=False)
        ax.grid(axis="x", color=GRID, linewidth=0.4)
        panel_title(ax, workload)
    axes[-1].set_xlabel("Total misses per 1,000 operations, budget x0.5", color=INK)
    handles = [Patch(facecolor=color, hatch=hatch, edgecolor="white", linewidth=0.3, label=label)
               for label, _, color, hatch in CAUSE_GROUPS]
    fig.legend(handles=handles, loc="outside upper center", ncol=2, frameon=False,
               columnspacing=0.8, handletextpad=0.5)
    note("fig-miss-causes: the causes summed per design differ from its median total by at "
         f"most {worst:.2f} (medians of the parts do not add to the median of the whole)")
    save(fig, "fig-miss-causes")


# ---------------------------------------------------------------- figure 3

def fig_bits_per_line():
    """Tracking bits per tracked line against the number of accelerators, calculated."""
    bits = {}
    budget = {}
    for name in ("data.csv", "calculated.csv"):
        with open(BITS_PER_LINE / name, newline="") as handle:
            for row in csv.DictReader(handle):
                if row["directory_size"] != "0.25":
                    continue
                key = (row["mode"], int(row["accelerators"]))
                value = float(row["bits_per_line_tracked"])
                assert bits.setdefault(key, value) == value, key  # same in every workload
                budget[int(row["accelerators"])] = float(row["budget_bits_per_cached_line"])
    modes = ["line", "region", "region_sectored", "dual_pool"]
    counts = sorted(budget)
    fig, ax = plt.subplots(figsize=(ONE_COLUMN, 2.35), layout="constrained")
    dotted = (0, (1.5, 1.5))
    ax.plot([math.log2(c) for c in counts], [budget[c] for c in counts], color="#444444",
            linestyle=dotted, linewidth=1.1, zorder=1)
    for mode in modes:
        series = sorted((c, v) for (m, c), v in bits.items() if m == mode)
        assert [c for c, _ in series] == counts, mode
        plot_mode(ax, mode, [math.log2(c) for c, _ in series], [v for _, v in series], 0.5)
    ax.set_yscale("log")
    ax.set_ylim(1, 50)
    ax.set_yticks([1, 2, 5, 10, 20, 50], ["1", "2", "5", "10", "20", "50"])
    ax.minorticks_off()
    ax.set_xticks([math.log2(c) for c in counts], [str(c) for c in counts])
    ax.set_xlim(-0.2, math.log2(counts[-1]) + 0.2)
    ax.set_xlabel("Accelerators, with 4 CPUs", color=INK)
    ax.set_ylabel("Tracking bits per tracked line", color=INK)
    style_axes(ax)
    budget_line = Line2D([], [], color="#444444", linestyle=dotted, linewidth=1.1,
                         label="Budget at x0.25")
    fig.legend(handles=mode_handles(modes) + [budget_line], loc="outside upper center", ncol=3,
               frameon=False, handlelength=2.6, columnspacing=1.0,
               handletextpad=0.4)
    save(fig, "fig-bits-per-line")


# ---------------------------------------------------------------- reuse sweep

def fig_reuse_entries():
    """Reuse sweep: misses against how full a design's entries would have to be.

    One point per design, workload and budget. x is what the agents keep cached over the
    entries the design has for it: lines over line entries for line, touched regions over
    region entries for the others (dual: its region table; pool: the whole pool). y is the
    design's total misses over coarse region's in the same cell, which never runs out of
    entries in this sweep."""
    entries = {(row["mode"], float(row["budget_factor"])): int(row["entries"])
               for row in read_data_rows(REUSE_ENTRIES)}
    rows = summary(REUSE_SWEEP)
    fig, ax = plt.subplots(figsize=(ONE_COLUMN, 2.35), layout="constrained")
    ax.axvline(1.0, color="#444444", linewidth=0.6, linestyle=(0, (1.5, 1.5)), zorder=1)
    for mode in MODES:
        if mode == "region":
            continue
        xs, ys = [], []
        for trace in read_data_rows(REUSE_FOOTPRINT):
            workload = (f"partitioned_reuse-headline-u{round(float(trace['share']) * 100)}"
                        f"-l{trace['lines_per_region']}")
            cached = int(trace["lines_touched" if mode == "line" else "regions_touched"])
            for factor in (1.0, 0.5, 0.25):
                xs.append(cached / entries[(mode, factor)])
                ys.append(rows[(workload, mode, factor)]["misses"]
                          / rows[(workload, "region", factor)]["misses"])
        style = STYLE[mode]
        ax.plot(xs, ys, color=style["color"], marker=style["marker"], linestyle="none",
                markersize=MARKER_SIZE[mode], markeredgecolor="white", markeredgewidth=0.3)
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xticks([0.1, 0.25, 0.5, 1, 2, 4], ["0.1", "0.25", "0.5", "1", "2", "4"])
    ax.set_yticks([1, 2, 5, 10, 20], ["1×", "2×", "5×", "10×", "20×"])
    ax.minorticks_off()
    ax.set_xlabel("Directory load (cached items per entry)", color=INK)
    ax.set_ylabel("Misses relative to region directory", color=INK)
    ax.text(0.93, 20, "directory full", ha="right", va="top", fontsize=7, color="#444444")
    style_axes(ax)
    fig.legend(handles=[Line2D([], [], color=STYLE[m]["color"], marker=STYLE[m]["marker"],
                               linestyle="none", markersize=MARKER_SIZE[m] + 0.5,
                               markeredgecolor="white", markeredgewidth=0.3,
                               label=STYLE[m]["label"])
                        for m in MODES if m != "region"],
               loc="outside upper center", ncol=2, frameon=False, columnspacing=1.0,
               handletextpad=0.2)
    save(fig, "fig-reuse-entries")


# ---------------------------------------------------------------- figure 4

def table_areas():
    """({(mode, budget factor): table area in mm2}, {same: published ratio to line at the
    same budget}) from step A of the synthesis."""
    areas = {}
    published = {}
    for row in read_data_rows(AREA_EQUAL_BITS):
        key = (row["mode"], float(row["budget_factor"]))
        areas[key] = float(row["total_mm2"])
        published[key] = float(row["area_over_line_same_budget_as_published"])
    for (mode, factor), area in areas.items():
        ratio = area / areas[("line", factor)]
        assert abs(ratio - published[(mode, factor)]) < 0.002, (mode, factor, ratio)
    return areas, published


def fig_storage_area():
    """Excess misses against table area at equal tracking bits (synthesis estimate)."""
    areas, _ = table_areas()
    line_x1_area = areas[("line", 1.0)]
    fig, axes = plt.subplots(2, 1, figsize=(ONE_COLUMN, 3.9), sharex=True, layout="constrained")
    for ax, workload in zip(axes, ["bulk_shared", "partitioned_reuse"]):
        reference, _, stand_in = reference_misses(workload)
        largest = 0.0
        for mode in MODES:
            chosen = [(areas[(mode, factor)] / line_x1_area, misses - reference)
                      for factor, _, misses in storage_curve(workload, mode)
                      if (mode, factor) in areas]
            assert len(chosen) == len(BUDGETS), (workload, mode)
            largest = max(largest, *(y for _, y in chosen))
            plot_mode(ax, mode, [x for x, _ in chosen], [y for _, y in chosen])
        ax.axhline(0, color="#555555", linewidth=0.5, zorder=1)
        set_excess_limits(ax, largest)
        ax.set_xscale("log")
        style_axes(ax)
        panel_title(ax, workload, stand_in)
    fig.supylabel("Excess misses per 1,000 operations", fontsize=7, color=INK)
    axes[-1].set_xticks([0.3, 0.5, 1.0], ["0.3", "0.5", "1"])
    axes[-1].minorticks_off()
    axes[-1].set_xlim(0.28, 1.5)
    axes[-1].set_xlabel("Table area, relative to the line directory at x1", color=INK)
    fig.legend(handles=mode_handles(), loc="outside upper center", ncol=3, frameon=False,
               handlelength=2.6, columnspacing=1.0, handletextpad=0.4)
    save(fig, "fig-storage-area")


# ---------------------------------------------------------------- tables

TEX_ESCAPES = {"&": r"\&", "%": r"\%", "#": r"\#", "_": r"\_", "$": r"\$", "<": r"$<$",
               ">": r"$>$", "~": r"\textasciitilde{}", "^": r"\^{}", "\\": r"\textbackslash{}",
               "{": r"\{", "}": r"\}"}


def tex(text):
    """Escape text for LaTeX. An unescaped % would silently cut a table row."""
    return "".join(TEX_ESCAPES.get(c, c) for c in text)


def tex_name(name):
    return r"\texttt{" + tex(name) + "}"


def number_text(value, bold=False):
    text = f"{value:.2f}" if value < 10 else f"{value:.1f}"
    return r"\textbf{" + text + "}" if bold else text


def best_flags(values):
    """True for the one value that is below 0.95 times every other value."""
    ordered = sorted(values)
    return [v == ordered[0] and ordered[0] < 0.95 * ordered[1] for v in values]


def check_columns(rows, separators, name):
    """Every row must have the same number of column separators (no LaTeX here to catch it)."""
    for row in rows:
        assert row.count("&") - row.count(r"\&") == separators, (name, row)


def write_table(name, column_spec, header, blocks, comments, size_command=r"\scriptsize",
                tabcolsep="2.5pt"):
    """Write report/tables/<name>.tex: a booktabs tabular, rows grouped in blocks."""
    out = ["% Written by report/make_figures.py from results/report/; do not edit by hand."]
    out += comments
    out.append(r"\begingroup" + size_command + r"\setlength{\tabcolsep}{" + tabcolsep + "}")
    out.append(r"\begin{tabular}{" + column_spec + "}")
    out += [r"\toprule", header]
    for block in blocks:
        out.append(r"\midrule")
        out += block
    out += [r"\bottomrule", r"\end{tabular}\endgroup"]
    TABLES.mkdir(parents=True, exist_ok=True)
    (TABLES / f"{name}.tex").write_text("\n".join(out) + "\n")


def table_misses():
    """Total misses per 1,000 operations: 13 workloads, five designs, three budgets."""
    blocks = []
    for group in (WORKLOADS_HEADLINE, WORKLOADS_V2):
        rows = []
        for workload in group:
            cells = []
            for _, factor in BUDGETS:
                values = [headline_row(workload, m, factor)["misses"] for m in MODES]
                cells += [number_text(v, f) for v, f in zip(values, best_flags(values))]
            rows.append(f"{tex_name(workload)} & " + " & ".join(cells) + r" \\")
        check_columns(rows, 15, "tab-misses")
        blocks.append(rows)
    letters = " & ".join("L & R & S & T & P".split(" & ") * 3)
    header = (" & " + " & ".join(r"\multicolumn{5}{c}{" + label + "}" for label, _ in BUDGETS)
              + " \\\\\n" + " ".join(r"\cmidrule(lr){%d-%d}" % (2 + 5 * i, 6 + 5 * i)
                                     for i in range(3)) + "\nWorkload & " + letters + r" \\")
    comments = [
        "% Sources: results/report/headline (first block, 20 seeds; handoff, gemm, llm_decode and "
        "flag_queue have one seed standing for all)",
        "% and results/report/headline-v2 (second block, 20 seeds).",
        "% L line, R region, S sectored, T dual (two tables), P dual (pool). Bold: below 0.95 "
        "times every other design."]
    write_table("tab-misses", "l" + "c" * 15, header, blocks, comments, tabcolsep="2pt")


def table_software():
    """Break-even k* of best-case software, from the per-seed cells of software_baseline.py."""
    cells = {}
    for row in read_data_rows(SOFTWARE_CELLS):
        if row["variant"] == "software" and row["budget"] == "x1":
            cells.setdefault(short(row["workload"]), []).append(row)
    assert set(cells) == set(SOFTWARE_WORKLOADS), sorted(cells)

    def median(workload, column):
        return statistics.median(float(r[column]) for r in cells[workload])

    rows = []
    for workload in SOFTWARE_WORKLOADS:
        # All seven presets hand over exact lines (workloads/generators/README.md).
        rows.append(f"{tex_name(workload)} & exact & {median(workload, 'kstar_new_serial'):.1f} & "
                    f"{median(workload, 'kstar_new_maint35'):.2f} & "
                    f"{median(workload, 'kstar_new_maint50'):.2f} & "
                    f"{median(workload, 'C_unit_new_serial'):.3f} \\\\")
    check_columns(rows, 5, "tab-software")
    header = (r"Workload & Scope & $k^*$ & \shortstack{$k^*$ at\\35} & \shortstack{$k^*$ at\\50} "
              r"& \shortstack{Maint.\\cycles/op} \\")
    comments = [
        "% Source: results/report/batch2-headline/software-baseline-cells.csv (scripts/"
        "software_baseline.py; see SOURCE.txt there).",
        "% Medians over seeds; budget x1; software mode; c_handoff charged on every mode; serial "
        "cost model; scan not priced."]
    write_table("tab-software", "lccccc", header, [rows], comments)


def table_accelerator_setting():
    """Messages, memory accesses and modeled cycles of the accelerator settings and software,
    over the cheapest tracked mode, as a geometric mean over the seven software workloads."""
    rows_by_key = {}
    for path in (BATCH2, BATCH2_SEED1):
        for (workload, mode, factor), row in summary(path).items():
            if workload in SOFTWARE_WORKLOADS:
                rows_by_key[(workload, mode, factor)] = row
    # Memory accesses are memory line reads plus writes.
    metrics = [["messages.total_per_1k_median"],
               ["memory_line_reads_per_1k_median", "memory_line_writes_per_1k_median"],
               ["modeled_cycles_per_op_median"]]

    def value(workload, mode, factor, columns):
        key_factor = None if mode.startswith("software") else factor  # software has no budget
        return sum(number(rows_by_key[(workload, mode, key_factor)], c) for c in columns)

    def ratio(mode, factor, columns):
        tracked = [m for m in ("line", "region", "dual") if m != mode]  # a mode leaves itself out
        logs = [math.log(value(w, mode, factor, columns)
                         / min(value(w, m, factor, columns) for m in tracked))
                for w in SOFTWARE_WORKLOADS]
        return math.exp(sum(logs) / len(logs))

    groups = [("Accelerator cache tracked", [("Line", "line"), ("Region", "region"),
                                             ("Dual (two tables)", "dual")]),
              ("No accelerator cache (uncached)", [("Line", "line_uncached"),
                                                   ("Region", "region_uncached"),
                                                   ("Dual (two tables)", "dual_uncached")]),
              ("Self-invalidating accelerator cache", [("Line", "line_self_invalidate"),
                                                       ("Region", "region_self_invalidate"),
                                                       ("Dual (two tables)",
                                                        "dual_self_invalidate")]),
              ("Best-case software", [("Cached", "software"),
                                      ("Uncached", "software_uncached")])]
    blocks = []
    for title, settings in groups:
        rows = []
        for label, mode in settings:
            cells = ["/".join(f"{ratio(mode, factor, columns):.2f}" for _, factor in BUDGETS)
                     for columns in metrics]
            rows.append(r"\quad " + f"{tex(label)} & " + " & ".join(cells) + r" \\")
        check_columns(rows, 3, "tab-accelerator-setting")
        blocks.append([r"\multicolumn{4}{l}{" + tex(title) + r"} \\"] + rows)
    header = (r"& Messages & \shortstack{Memory\\accesses} & \shortstack{Modeled\\cycles} \\"
              "\n" r"& \multicolumn{3}{c}{x1/x0.5/x0.25} \\")
    comments = [
        "% Sources: results/report/batch2-headline and batch2-headline-s1. Geometric mean over the "
        "seven workloads with a software run of each mode's median",
        "% over the cheapest tracked mode (line, region or dual) of the same workload and budget; "
        "a tracked mode leaves itself out. Modeled cycles use assumed base coefficients."]
    write_table("tab-accelerator-setting", "lccc", header, blocks, comments, tabcolsep="2pt")


def table_cost():
    """Table area at equal bits, read path, control logic and RTL cycles, per design."""
    areas_mm2, _ = table_areas()
    cost = {row["mode"]: row for row in read_data_rows(DESIGN_COST)}
    rows = []
    for mode in MODES:
        areas = [f"{areas_mm2[(mode, factor)] / areas_mm2[('line', factor)]:.2f}"
                 for _, factor in BUDGETS]
        c = cost[mode]
        rows.append(f"{tex(STYLE[mode]['label'])} & " + " & ".join(areas)
                    + f" & {c['read_path_2ns_ns']} & {c['logic_over_line']} & "
                    f"{c['rtl_cycles_over_line']} \\\\")
    check_columns(rows, 6, "tab-cost")
    header = (r"Design & \multicolumn{3}{c}{Table area} & Read path & Logic & RTL \\" + "\n"
              r"\cmidrule(lr){2-4}" + "\n" + r"& x1 & x0.5 & x0.25 & (ns) & area & cycles \\")
    comments = [
        "% Sky130 synthesis; SRAM from CACTI (fakeram). Area: step A, each table alone at equal "
        "tracking bits, over line's table at the same budget.",
        "% Read path: 2 ns clock, met by no point. Logic: step B, flip-flop tables, equal entries, "
        "over line. RTL cycles: random trace, x0.25, over line.",
        "% Sources: results/report/synthesis/."]
    write_table("tab-cost", "lcccccc", header, [rows], comments)


def table_real_traces():
    """Total misses of the real-program traces at x0.5 and x0.25."""
    rows_by_key = summary(FINAL_WORKLOADS)
    blocks = []
    for label, factor in BUDGETS[1:]:
        block = [r"\multicolumn{6}{l}{Budget " + label + r"} \\"]
        data_rows = []
        for program, traces in REAL_TRACES.items():
            block.append(r"\multicolumn{6}{l}{" + tex_name(program) + r"} \\")
            for trace in traces:
                values = [rows_by_key[(f"{program}-{trace}", m, factor)]["misses"] for m in MODES]
                cells = [number_text(v, f) for v, f in zip(values, best_flags(values))]
                data_rows.append(r"\quad " + tex(trace.replace("-", " ")) + " & "
                                 + " & ".join(cells) + r" \\")
                block.append(data_rows[-1])
        check_columns(data_rows, 5, "tab-real-traces")
        blocks.append(block)
    comments = [
        "% Source: results/report/final-workloads (one run per trace and budget).",
        "% L line, R region, S sectored, T dual (two tables), P dual (pool). Bold: below 0.95 "
        "times every other design."]
    write_table("tab-real-traces", "lccccc", r"Trace & L & R & S & T & P \\", blocks, comments)


def with_meaning(value, meaning):
    """A value, then in italics on the next line what it measures (unless there is none)."""
    if meaning == "-":
        return tex(value)
    return tex(value) + r"\newline{\itshape " + tex(meaning) + "}"


def table_prior_work():
    """Our numbers beside CGCT, HSC and MGD, each with what it measures."""
    rows = []
    previous = None
    for row in read_data_rows(PRIOR_WORK):
        paper = "" if row["paper"] == previous else row["paper"]
        previous = row["paper"]
        rows.append(f"{tex(paper)} & {tex(row['quantity'])} & "
                    f"{with_meaning(row['paper_value'], row['paper_measures'])} & "
                    f"{with_meaning(row['ours'], row['ours_counts'])} \\\\")
    check_columns(rows, 3, "tab-prior-work")
    header = (r"Paper & Quantity & Paper's value, and what it measures & "
              r"Ours, and what is counted \\")
    comments = [
        "% Source: results/report/prior-work/prior-work.csv, from results/README.md. Ours is model "
        "only on synthetic traces unless a row says Sky130 synthesis."]
    write_table("tab-prior-work", r"@{}p{0.5in}p{1.3in}p{2.6in}p{2.5in}@{}", header, [rows],
                comments, size_command=r"\scriptsize\raggedright", tabcolsep="3pt")


def main():
    plt.rcParams.update({
        "font.family": "DejaVu Sans", "font.size": 7,
        "axes.labelsize": 7, "xtick.labelsize": 7, "ytick.labelsize": 7,
        "axes.linewidth": AXIS_WIDTH, "legend.fontsize": 7, "legend.frameon": False,
        "pdf.fonttype": 42, "ps.fonttype": 42, "figure.facecolor": "white",
        "hatch.linewidth": 0.4,
    })
    fig_storage_misses()
    table_storage_crossing()
    fig_miss_causes()
    fig_bits_per_line()
    fig_storage_area()
    fig_reuse_entries()
    table_misses()
    table_software()
    table_accelerator_setting()
    table_cost()
    table_prior_work()
    table_real_traces()
    for path in (STORAGE_GRID_NEW, LINE_X2_NEW):
        state = "in use" if path.exists() else "not there yet, using the fallback"
        print(f"{path.relative_to(ROOT)}: {state}")
    for text in notes:
        print("note:", text)


if __name__ == "__main__":
    main()
