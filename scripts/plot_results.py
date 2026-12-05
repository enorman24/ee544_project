#!/usr/bin/env python3
"""Plot a mode comparison's summary.csv (`make plots`).

Reads results/<experiment>/summary.csv, written by compare_modes.py, and writes one
figure per question into results/<experiment>/plots/ (or --out); the misses-vs-budget
figure has one version per mode family (FAMILIES), drawn when the summary has the family's
modes, and a mode no family knows is an error. Columns are looked up
by name, so a summary.csv that lacks one fails with the column's name. The spread of
misses over seeds is the summary's bootstrap interval of the median (none where every
seed agrees); raw.csv is not read. With several region sizes in the summary, every
figure but the storage one is drawn at the size --region-lines picks; the storage figure
(misses relative to line mode against the bits used) has every size.
"""

import argparse
import csv
import math
from pathlib import Path
import re
import sys
import textwrap

import matplotlib

matplotlib.use("Agg")  # files only; no display needed
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.lines import Line2D  # noqa: E402
from matplotlib.patches import Patch  # noqa: E402

DIRECTORY_MODES = ("line", "region", "dual")
# Modes without a directory, so without a budget: each is a dashed horizontal line, software
# at every read grant and broadcast at its own.
NO_BUDGET_MODES = ("software", "broadcast", "software_uncached", "software_mixed")
# The mode switching modes are in no figure: they are in no cell, and their labels print
# only with summary.md's Mode switching section (decision 0025 row 12).
SWITCH_MODES = ("switch_oracle", "switch_profiled")
# Okabe-Ito colors (distinguishable with common color blindness); the markers keep
# the modes apart in grayscale too. One style per mode in every figure.
MODE_STYLE = {
    "line": {"color": "#0072B2", "marker": "o"},
    "region": {"color": "#E69F00", "marker": "s"},
    "dual": {"color": "#009E73", "marker": "^"},
    "software": {"color": "#555555", "marker": "x"},
    "broadcast": {"color": "#AA4499", "marker": "+"},
    "region_sectored": {"color": "#D55E00", "marker": "D"},
    "dual_bypass_charged": {"color": "#CC79A7", "marker": "*"},
    "dual_bypass": {"color": "#56B4E9", "marker": "P", "linestyle": ":"},
    "dual_merge": {"color": "#D55E00", "marker": "v"},
    "dual_pool": {"color": "#56B4E9", "marker": "P"},
    "dual_pool_merge": {"color": "#CC79A7", "marker": "D"},
    # The hashed pool index (dash-dot) and the region victim probe (dashed) share their base
    # mode's color and marker.
    "dual_pool_hash": {"color": "#56B4E9", "marker": "P", "linestyle": "-."},
    "dual_pool_merge_hash": {"color": "#CC79A7", "marker": "D", "linestyle": "-."},
    # The skewed pool (dotted, and loosely dashed with relocation) shares dual_pool_merge's color.
    "dual_pool_merge_skew": {"color": "#CC79A7", "marker": "d", "linestyle": ":"},
    "dual_pool_merge_skew_relocate": {"color": "#CC79A7", "marker": "d", "linestyle": (0, (5, 5))},
    "dual_region_probe": {"color": "#009E73", "marker": "^", "linestyle": "--"},
    "dual_pool_region_probe": {"color": "#56B4E9", "marker": "P", "linestyle": "--"},
    "dual_pool_merge_region_probe": {"color": "#CC79A7", "marker": "D", "linestyle": "--"},
    # The region victim choice (dash-dot-dot) shares its base mode's color and marker.
    "dual_fewest_lines": {"color": "#009E73", "marker": "^", "linestyle": (0, (3, 1, 1, 1, 1, 1))},
    "dual_pool_fewest_lines": {"color": "#56B4E9", "marker": "P", "linestyle": (0, (3, 1, 1, 1, 1, 1))},
    "region_sectored_fewest_lines": {"color": "#D55E00", "marker": "D", "linestyle": (0, (3, 1, 1, 1, 1, 1))},
    # Region entries for accelerators only (densely dashed) share their base mode's color and marker.
    "dual_role": {"color": "#009E73", "marker": "^", "linestyle": (0, (5, 1))},
    "dual_pool_role": {"color": "#56B4E9", "marker": "P", "linestyle": (0, (5, 1))},
    # Region buffer, region fill and the non-inclusive modes. A _charged mode is solid and its
    # twin that keeps its tables outside the budget is dotted, in the same color and marker.
    "region_buffer_charged": {"color": "#7B3294", "marker": "<"},
    "region_buffer": {"color": "#7B3294", "marker": "<", "linestyle": ":"},
    "region_fill": {"color": "#D55E00", "marker": "X"},
    "dual_fill": {"color": "#009E73", "marker": "X"},
    "line_hidden": {"color": "#56B4E9", "marker": "H", "linestyle": "--"},
    "dual_hidden": {"color": "#CC79A7", "marker": "h", "linestyle": "--"},
    # The probe filters on dual_bypass (dual_bypass and dual_bypass_charged are above).
    "dual_bypass_resync_charged": {"color": "#D55E00", "marker": ">"},
    "dual_bypass_resync": {"color": "#D55E00", "marker": ">", "linestyle": ":"},
    "dual_bypass_split_charged": {"color": "#0072B2", "marker": "<"},
    "dual_bypass_split": {"color": "#0072B2", "marker": "<", "linestyle": ":"},
    "dual_bypass_resync_split_charged": {"color": "#7B3294", "marker": "X"},
    "dual_bypass_resync_split": {"color": "#7B3294", "marker": "X", "linestyle": ":"},
    # Untracked accelerators: the tracked mode's color, a tri marker for uncached and a caret
    # (matplotlib's integer caret markers) for self_invalidate. No misses figure has them,
    # since their accelerator writes are not misses (docs/metrics.md, Untracked accelerator
    # counters); the storage figure plots them like every mode.
    "line_uncached": {"color": "#0072B2", "marker": "1"},
    "region_uncached": {"color": "#E69F00", "marker": "2"},
    "dual_uncached": {"color": "#009E73", "marker": "3"},
    "software_uncached": {"color": "#555555", "marker": "4"},
    "line_self_invalidate": {"color": "#0072B2", "marker": 4},
    "region_self_invalidate": {"color": "#E69F00", "marker": 5},
    "dual_self_invalidate": {"color": "#009E73", "marker": 6},
    # Tracked and untracked accelerators together: the _uncached style, densely dotted.
    "line_mixed": {"color": "#0072B2", "marker": "1", "linestyle": (0, (1, 1))},
    "region_mixed": {"color": "#E69F00", "marker": "2", "linestyle": (0, (1, 1))},
    "dual_mixed": {"color": "#009E73", "marker": "3", "linestyle": (0, (1, 1))},
    "software_mixed": {"color": "#555555", "marker": "4", "linestyle": (0, (1, 1))},
    # Range policies: the base mode's color, dash-dotted. Like the untracked accelerator modes they
    # have no misses figure, since an uncached range's accelerator accesses are not misses
    # (docs/metrics.md, Range policy counters); the storage figure plots them like every mode.
    "line_ranges": {"color": "#0072B2", "marker": "o", "linestyle": "-."},
    "region_ranges": {"color": "#E69F00", "marker": "s", "linestyle": "-."},
    "dual_ranges": {"color": "#009E73", "marker": "^", "linestyle": "-."},
}
# Generated modes, one per value in the experiment, get a style in check_modes by value order:
# the fixed splits dual_line<p> (dashed, so the controls stand apart from the variants they are
# compared with) and the bypassed-line filter modes dual_bypass_bloom<m> with their _charged
# twin (the twin solid, the other dotted, sharing color and marker).
SPLIT_STYLES = [{"color": "#000000", "marker": "p", "linestyle": "--"},
                {"color": "#7B3294", "marker": "h", "linestyle": "--"},
                {"color": "#8C6D31", "marker": "H", "linestyle": "--"},
                {"color": "#1B7837", "marker": "d", "linestyle": "--"}]
BLOOM_STYLES = [{"color": "#000000", "marker": "8"},
                {"color": "#999933", "marker": "d"},
                {"color": "#882255", "marker": "H"},
                {"color": "#44AA99", "marker": "P"}]
SPLIT_MODE = re.compile(r"^dual_line(\d+)$")
BLOOM_MODE = re.compile(r"^dual_bypass_bloom(\d+)$")
BLOOM_CHARGED_MODE = re.compile(r"^dual_bypass_bloom(\d+)_charged$")
# Placeholders in FAMILIES for the generated modes found in the summary.
GENERATED_MODES = {"dual_line<p>": SPLIT_MODE, "dual_bypass_bloom<m>": BLOOM_MODE,
                   "dual_bypass_bloom<m>_charged": BLOOM_CHARGED_MODE}
# Modes whose bypass or region-buffer tables are outside the budget; a mode ending in _charged
# has them inside it.
TABLES_OUTSIDE_BUDGET = ("dual_bypass", "dual_bypass_resync", "dual_bypass_split",
                         "dual_bypass_resync_split", "region_buffer")
# The bypass-eligible share figure also shows the equal-storage mode of each probe filter.
BYPASS_SHARE_MODES = ("region", "dual", "dual_bypass_charged", "dual_bypass_resync_charged",
                      "dual_bypass_split_charged", "dual_bypass_resync_split_charged",
                      "dual_bypass_bloom<m>_charged")
# (figure name, title, baseline modes, the family's own modes, note). A figure is drawn only
# when the summary has rows for one of the own modes. The bypass families lead with the
# charged mode (docs/metrics.md, Owner bypass storage). A placeholder in GENERATED_MODES
# stands for the modes of that form found in the summary.
FAMILIES = [
    ("misses-vs-budget", "Coherence-caused misses vs. directory budget",
     (), ("line", "region", "dual", "software", "broadcast"),
     "dashed: software and broadcast modes (no directory, no budget)."),
    ("misses-vs-budget-sectored", "Sectored regions vs. region and line baselines",
     ("region",), ("region_sectored",), ""),
    ("misses-vs-budget-owner-bypass", "Owner bypass vs. dual",
     ("dual",), ("dual_bypass_charged", "dual_bypass"),
     "dual_bypass_charged: bypass tables charged to the budget, the equal-storage comparison; "
     "dual_bypass: tables kept outside the budget."),
    ("misses-vs-budget-variants", "Dual variants vs. dual",
     ("dual",), ("dual_merge", "dual_pool", "dual_pool_merge", "dual_pool_hash", "dual_pool_merge_hash",
                 "dual_pool_merge_skew", "dual_pool_merge_skew_relocate", "dual_line<p>"),
     "dual_line<p>: fixed split with p% of the budget on lines; _hash: hashed pool index; _skew: skewed "
     "pool with least-recent touch (_relocate: one-move walk), labels in summary.md."),
    ("misses-vs-budget-region-probe", "Region victim probe vs. its base dual modes",
     ("dual", "dual_pool", "dual_pool_merge"),
     ("dual_region_probe", "dual_pool_region_probe", "dual_pool_merge_region_probe"),
     "dashed: one masked region probe per region victim; misses equal the base mode's, "
     "messages and bytes are in summary.md."),
    ("misses-vs-budget-fewest-lines", "Region victim choice vs. its base modes",
     ("dual", "dual_pool", "region_sectored"),
     ("dual_fewest_lines", "dual_pool_fewest_lines", "region_sectored_fewest_lines"),
     "dash-dot-dot: a region victim is the set's region entry with the fewest lines; victims "
     "and invalidations are in summary.md."),
    ("misses-vs-budget-role", "Region entries for accelerators only vs. their base modes",
     ("dual", "dual_pool"), ("dual_role", "dual_pool_role"),
     "densely dashed: only accelerators own region entries, at the same tables; the capacity table "
     "and the role counters are in summary.md."),
    ("misses-vs-budget-region-buffer", "Region buffer vs. region",
     ("region",), ("region_buffer_charged", "region_buffer"),
     "region_buffer_charged: buffer tables charged to the budget, the equal-storage comparison; "
     "region_buffer: tables kept outside the budget."),
    ("misses-vs-budget-region-fill", "Region fill vs. its base modes",
     ("region", "dual"), ("region_fill", "dual_fill"), ""),
    ("misses-vs-budget-probe-filters-charged", "Probe filters vs. dual_bypass, equal storage",
     ("dual", "dual_bypass_charged"),
     ("dual_bypass_resync_charged", "dual_bypass_split_charged", "dual_bypass_resync_split_charged",
      "dual_bypass_bloom<m>_charged"),
     "Bypass tables and filter bits charged to the budget. resync: held_mask; split: recently-split "
     "filter; bloom<m>: bypassed-line filter of m bits per agent."),
    ("misses-vs-budget-probe-filters", "Probe filters vs. dual_bypass, tables outside the budget",
     ("dual", "dual_bypass"),
     ("dual_bypass_resync", "dual_bypass_split", "dual_bypass_resync_split", "dual_bypass_bloom<m>"),
     "Bypass tables kept outside the budget; filter bits are in tracking_bits, so they exceed it. "
     "resync: held_mask; split: recently-split filter; bloom<m>: bypassed-line filter of m bits per agent."),
    ("misses-vs-budget-non-inclusive", "Non-inclusive directory vs. line and dual",
     ("line", "dual"), ("line_hidden", "dual_hidden"),
     "line_hidden, dual_hidden: the filter's bits are charged to the budget, so their tables are smaller."),
]
# Paul Tol's muted palette, for miss causes (a different set from the modes' colors).
CAUSE_COLORS = ["#332288", "#88CCEE", "#44AA99", "#117733", "#999933", "#DDCC77",
                "#CC6677", "#882255", "#AA4499"]
CAUSE_COLUMN = re.compile(r"^(data|permission)_miss_causes\.(\w+)_per_1k_median$")
SYNTHETIC_LABEL = "Synthetic workloads, model only; not application executions."
LABEL = SYNTHETIC_LABEL  # every figure's label; main sets it from summary.csv with data_label
PANEL_COLUMNS = 3
# Coherence-caused misses per 1,000 records below this count as this in the storage figure's
# ratios, numerator and denominator, so a workload whose line mode at x1 has none stays defined.
MISS_FLOOR = 0.1
# Line styles that tell region sizes apart in the storage figure, smallest R first.
SIZE_STYLES = ["-", "--", ":", "-.", (0, (5, 1, 1, 1, 1, 1))]
ADVERSARIAL_PATTERN = "adversarial"  # compare_modes.ADVERSARIAL_PATTERN


def data_label(rows):
    """The figures' label: which workloads are real-program traces (docs/metrics.md,
    Comparison discipline). A summary.csv without the synthetic column is synthetic."""
    real = list(dict.fromkeys(r["workload"] for r in rows if r.get("synthetic") == "False"))
    if not real:
        return SYNTHETIC_LABEL
    if len(real) == len({r["workload"] for r in rows}):
        return "Real-program traces, model only; summary.md says how each was made."
    return (f"Synthetic workloads except the real-program traces {', '.join(real)}, model only; "
            "summary.md labels each.")


def read_summary(path):
    """Return summary.csv's rows as dicts; numeric text stays text until number() reads it."""
    with open(path, newline="") as handle:
        reader = csv.DictReader(handle)
        rows = list(reader)
        columns = reader.fieldnames or []
    required = ["workload", "mode", "read_grant", "budget", "budget_factor", "tracking_bits",
                "bypass_table_bits", "smallest_sufficient_budget"]
    for stat in ("median", "min", "max", "ci95_low", "ci95_high"):
        required.append(f"coherence_caused_misses_per_1k_{stat}")
    for stat in ("median", "min", "max"):
        required.append(f"bypass_eligible_share_{stat}")
    missing = [name for name in required if name not in columns]
    if missing:
        raise ValueError(f"{path} lacks column(s): {', '.join(missing)}")
    if not any(CAUSE_COLUMN.match(name) for name in columns):
        raise ValueError(f"{path} has no data_miss_causes.<cause>_per_1k_median or "
                         "permission_miss_causes.<cause>_per_1k_median column")
    if not rows:
        raise ValueError(f"{path} has no rows")
    return rows, columns


def number(row, column):
    return float(row[column]) if row[column] != "" else None


def choose_read_grant(rows, requested):
    grants = sorted({row["read_grant"] for row in rows
                     if row["mode"] not in ("software", "software_uncached", "software_mixed")})
    if requested is None and len(grants) == 1:
        return grants[0]
    if requested not in grants:
        raise ValueError(f"choose one read grant with --read-grant: {', '.join(grants)}")
    return requested


def choose_region_lines(rows, requested):
    """The region size the figures other than the storage one show: None without a region_lines
    column, else the summary's one size or the requested one. Line, software and broadcast rows have a
    blank size and appear at every size."""
    sizes = sorted({int(r["region_lines"]) for r in rows if r.get("region_lines", "") != ""})
    if not sizes:
        return None
    if requested is None and len(sizes) == 1:
        return sizes[0]
    if requested not in sizes:
        raise ValueError(f"choose one region size with --region-lines: {', '.join(map(str, sizes))}")
    return requested


def at_region_lines(rows, size):
    return [r for r in rows if size is None or r["region_lines"] in ("", str(size))]


def spread_band(row):
    """(low, high) of coherence-caused misses: the bootstrap interval, or the median when the
    seeds agree or the workload has one run (no interval)."""
    median = number(row, "coherence_caused_misses_per_1k_median")
    low, high = (number(row, f"coherence_caused_misses_per_1k_ci95_{end}") for end in ("low", "high"))
    return (median, median) if low is None else (low, high)


def budget_label(factor):
    return f"{factor:g}x"


def panel_grid(workloads, panel_width=4.6, panel_height=3.4):
    columns = min(PANEL_COLUMNS, len(workloads))
    rows = -(-len(workloads) // columns)
    fig, axes = plt.subplots(rows, columns, figsize=(panel_width * columns, panel_height * rows + 1.8),
                             squeeze=False)
    flat = list(axes.flat)
    for unused in flat[len(workloads):]:
        unused.set_visible(False)
    return fig, flat


def finish(fig, title, directory, name, formats, bottom=0.12):
    """Save the figure; `bottom` is the fraction of its height kept free for the legend and notes."""
    fig.suptitle(f"{title}\n{LABEL}", fontsize=12)
    fig.tight_layout(rect=(0, bottom, 1, 0.95))
    for suffix in formats:
        fig.savefig(directory / f"{name}.{suffix}", dpi=150)
    plt.close(fig)


def legend_label(mode):
    """The mode's name, with whether its bypass or buffer tables are charged to the budget."""
    if mode.endswith("_charged"):
        return f"{mode} (equal storage)"
    if mode in TABLES_OUTSIDE_BUDGET or BLOOM_MODE.match(mode):
        return f"{mode} (tables outside budget)"
    return mode


def fit_legend(fig, labels, caption, max_columns=4):
    """(columns, legend height, free bottom fraction) for a legend of `labels` above `caption`:
    as many columns as the figure's width holds, with the figure made taller when the legend
    rows and caption need more room than finish() leaves."""
    width, height = fig.get_size_inches()
    columns = max(1, min(max_columns, len(labels), int(width / (0.075 * max(map(len, labels)) + 0.6))))
    caption_inches = 0.16 * (caption.count("\n") + 1) + 0.15
    needed = caption_inches + 0.3 * -(-len(labels) // columns) + 0.2
    if needed > 1.0:
        height += needed - 1.0
        fig.set_size_inches(width, height)
    return columns, caption_inches / height, needed / height


def mode_legend(fig, modes, extra=(), ncol=None, y=0.035):
    handles = [Line2D([], [], color=MODE_STYLE[m]["color"], marker=MODE_STYLE[m]["marker"],
                      linestyle=MODE_STYLE[m].get("linestyle", "-"), label=legend_label(m))
               for m in modes]
    fig.legend(handles=handles + list(extra), loc="lower center", ncol=ncol or len(modes) + len(extra),
               frameon=False, bbox_to_anchor=(0.5, y))


def generated_modes(rows, pattern):
    """The summary's modes of one generated form (dual_line<p>, ...), smallest value first."""
    modes = {r["mode"] for r in rows if pattern.match(r["mode"])}
    return sorted(modes, key=lambda mode: int(pattern.match(mode).group(1)))


def check_modes(rows):
    """Fail on a mode no figure knows, rather than leaving it out of every figure."""
    generated = {m for pattern in GENERATED_MODES.values() for m in generated_modes(rows, pattern)}
    unknown = sorted({r["mode"] for r in rows} - set(MODE_STYLE) - generated)
    if unknown:
        raise ValueError(f"unknown mode(s) in the summary: {', '.join(unknown)}; "
                         "add them to MODE_STYLE and FAMILIES")
    for mode, style in zip(generated_modes(rows, SPLIT_MODE), SPLIT_STYLES * 8):  # more than styles repeat
        MODE_STYLE[mode] = style
    sizes = sorted({int(pattern.match(m).group(1)) for pattern in (BLOOM_MODE, BLOOM_CHARGED_MODE)
                    for m in generated_modes(rows, pattern)})
    for size, style in zip(sizes, BLOOM_STYLES * 8):
        MODE_STYLE[f"dual_bypass_bloom{size}_charged"] = style
        MODE_STYLE[f"dual_bypass_bloom{size}"] = dict(style, linestyle=":")


def expand_generated(modes, rows):
    """`modes` with each GENERATED_MODES placeholder replaced by the summary's modes of that form."""
    return [m for mode in modes
            for m in (generated_modes(rows, GENERATED_MODES[mode]) if mode in GENERATED_MODES else [mode])]


def family_modes(family, rows):
    """(modes to draw in order, whether the summary has any of the family's own modes)."""
    name, title, baseline, own, note = family
    present = {r["mode"] for r in rows}
    own = [m for m in expand_generated(own, rows) if m in present]
    return [m for m in baseline + tuple(own) if m in present], bool(own)


def plot_misses_vs_budget(family, rows, workloads, grant, directory, formats):
    name, title, baseline, own, note = family
    modes, has_own = family_modes(family, rows)
    if not has_own:
        return False
    fig, axes = panel_grid(workloads)
    for ax, workload in zip(axes, workloads):
        for mode in modes:
            if mode in NO_BUDGET_MODES:
                continue
            points = sorted((number(r, "budget_factor"), r) for r in rows
                            if r["workload"] == workload and r["mode"] == mode and r["read_grant"] == grant)
            if not points:
                continue
            factors = [factor for factor, _ in points]
            style = MODE_STYLE[mode]
            bands = [spread_band(r) for _, r in points]
            ax.fill_between(factors, [low for low, _ in bands], [high for _, high in bands],
                            color=style["color"], alpha=0.15, linewidth=0)
            ax.plot(factors, [number(r, "coherence_caused_misses_per_1k_median") for _, r in points],
                    color=style["color"], marker=style["marker"], markersize=5,
                    linestyle=style.get("linestyle", "-"))
        for mode in NO_BUDGET_MODES:
            flat = [r for r in rows if r["workload"] == workload and r["mode"] == mode
                    and r["read_grant"] in ("", grant)]
            if mode in modes and flat:
                ax.axhline(number(flat[0], "coherence_caused_misses_per_1k_median"),
                           color=MODE_STYLE[mode]["color"], linestyle="--")
        ax.set_xscale("log", base=2)
        ax.invert_xaxis()  # large budgets on the left, as in the tables
        factors = sorted({number(r, "budget_factor") for r in rows if r["budget_factor"] != ""})
        ax.set_xticks(factors, [budget_label(f) for f in factors])
        ax.minorticks_off()
        ax.set_title(workload, fontsize=10)
        ax.set_xlabel("budget (multiple of the workload's reference budget)", fontsize=8)
        ax.set_ylabel("coherence-caused misses\nper 1,000 records", fontsize=8)
        ax.set_ylim(bottom=0)
        ax.grid(alpha=0.3)
    caption = textwrap.fill("Lines: median over seeds (a real trace's one run); bands: bootstrap 95% interval "
                            "of the median (none where every seed gives the same value); " + note, 150)
    ncol, legend_y, bottom = fit_legend(fig, [legend_label(m) for m in modes], caption)
    mode_legend(fig, modes, ncol=ncol, y=legend_y)
    fig.text(0.5, 0.012, caption, ha="center", fontsize=7)
    finish(fig, title, directory, name, formats, bottom=bottom)
    return True


def plot_smallest_sufficient(rows, workloads, grant, directory, formats):
    fig, ax = plt.subplots(figsize=(8, 0.55 * len(workloads) + 2.4))
    offsets = {"line": -0.2, "region": 0.0, "dual": 0.2}
    unanswered = []
    for index, workload in enumerate(workloads):
        for mode in DIRECTORY_MODES:
            sweep = [r for r in rows if r["workload"] == workload and r["mode"] == mode
                     and r["read_grant"] == grant]
            label = sweep[0]["smallest_sufficient_budget"] if sweep else ""
            if label == "":
                unanswered.append(f"{workload} {mode}")
                continue
            factor = next(number(r, "budget_factor") for r in sweep if r["budget"] == label)
            style = MODE_STYLE[mode]
            ax.plot(factor, index + offsets[mode], linestyle="", color=style["color"],
                    marker=style["marker"], markersize=8)
    ax.set_xscale("log", base=2)
    ax.invert_xaxis()
    factors = sorted({number(r, "budget_factor") for r in rows if r["budget_factor"] != ""})
    ax.set_xticks(factors, [budget_label(f) for f in factors])
    ax.minorticks_off()
    ax.set_yticks(range(len(workloads)), workloads, fontsize=9)
    ax.invert_yaxis()
    ax.set_xlabel("smallest sufficient budget (multiple of the workload's reference budget)")
    ax.grid(alpha=0.3)
    mode_legend(fig, DIRECTORY_MODES)
    note = ("Sufficient: coherence-caused misses within the experiment's threshold of the "
            "largest budget's, for every larger budget too.")
    if unanswered:
        note += f"\nNo answer (runs missing): {', '.join(unanswered)}."
    fig.text(0.5, 0.012, note, ha="center", fontsize=7)
    finish(fig, "Smallest sufficient budget", directory, "smallest-sufficient-budget", formats)


def cause_columns(columns):
    """(column, label, kind) for every miss cause in the summary, data causes first."""
    causes = []
    for name in columns:
        match = CAUSE_COLUMN.match(name)
        if match:
            causes.append((name, f"{match.group(1)}: {match.group(2).replace('_', ' ')}", match.group(1)))
    return sorted(causes, key=lambda cause: cause[2] != "data")


def plot_miss_causes(rows, columns, workloads, grant, budget_factor, directory, formats):
    chosen = [r for r in rows if r["mode"] == "software"
              or (r["read_grant"] == grant and r["budget_factor"] != ""
                  and number(r, "budget_factor") == budget_factor)]
    if not any(r["mode"] != "software" for r in chosen):
        factors = sorted({number(r, "budget_factor") for r in rows if r["budget_factor"] != ""})
        raise ValueError(f"no budget {budget_factor:g}; the summary has {', '.join(f'{f:g}' for f in factors)}")
    # A cause that is zero everywhere would only clutter the legend.
    causes = [c for c in cause_columns(columns)
              if any(number(r, c[0]) for r in chosen if r[c[0]] != "")]
    fig, axes = panel_grid(workloads)
    modes = DIRECTORY_MODES + ("software",)
    for ax, workload in zip(axes, workloads):
        totals = [0.0]
        for position, mode in enumerate(modes):
            row = next((r for r in chosen if r["workload"] == workload and r["mode"] == mode), None)
            if row is None:
                continue
            bottom = 0.0
            for index, (column, _, kind) in enumerate(causes):
                value = number(row, column) or 0.0
                ax.bar(position, value, bottom=bottom, color=CAUSE_COLORS[index % len(CAUSE_COLORS)],
                       hatch="//" if kind == "permission" else None, edgecolor="white", linewidth=0.5)
                bottom += value
            totals.append(bottom)
        ax.set_ylim(0, 1.05 * max(totals))  # stacked bars do not always autoscale
        ax.set_xticks(range(len(modes)), modes, fontsize=8)
        ax.set_title(workload, fontsize=10)
        ax.set_ylabel("misses per 1,000 records", fontsize=8)
        ax.grid(axis="y", alpha=0.3)
    handles = [Patch(facecolor=CAUSE_COLORS[i % len(CAUSE_COLORS)], edgecolor="white",
                     hatch="//" if kind == "permission" else None, label=label)
               for i, (_, label, kind) in enumerate(causes)]
    fig.legend(handles=handles, loc="lower center", ncol=min(4, len(handles)), frameon=False, fontsize=8,
               bbox_to_anchor=(0.5, 0.03))
    fig.text(0.5, 0.008, "Solid: data misses (line absent). Hatched: permission misses (line present, "
             "wrong state). Cold and cache-replacement misses are not coherence-caused.",
             ha="center", fontsize=7)
    finish(fig, f"Miss causes at budget {budget_label(budget_factor)}", directory,
           "miss-causes", formats, bottom=0.17)


def plot_bypass_share(rows, workloads, grant, directory, formats):
    largest = max(number(r, "budget_factor") for r in rows if r["budget_factor"] != "")
    fig, ax = plt.subplots(figsize=(max(9, 1.1 * len(workloads) + 2), 5))
    present = {r["mode"] for r in rows}
    modes = [m for m in expand_generated(BYPASS_SHARE_MODES, rows) if m in present]
    width = 0.8 / len(modes)
    for position, mode in enumerate(modes):
        shift = (position - (len(modes) - 1) / 2) * width
        for index, workload in enumerate(workloads):
            row = next((r for r in rows if r["workload"] == workload and r["mode"] == mode
                        and r["read_grant"] == grant and r["budget_factor"] != ""
                        and number(r, "budget_factor") == largest), None)
            if row is None:
                continue
            median = 100 * number(row, "bypass_eligible_share_median")
            low = 100 * number(row, "bypass_eligible_share_min")
            high = 100 * number(row, "bypass_eligible_share_max")
            ax.bar(index + shift, median, width, color=MODE_STYLE[mode]["color"],
                   yerr=[[median - low], [high - median]], capsize=3)
    ax.set_xticks(range(len(workloads)), workloads, rotation=30, ha="right", fontsize=8)
    ax.set_ylabel("bypass-eligible share of demand lookups (%)")
    ax.set_ylim(0, 100)
    ax.grid(axis="y", alpha=0.3)
    caption = textwrap.fill("An upper bound on the lookups a region permission buffer could skip, "
                            "not lookups saved. Bars: median over seeds (a real trace's one run); "
                            "whiskers: min to max.", int(15 * fig.get_size_inches()[0]))
    ncol, legend_y, bottom = fit_legend(fig, [legend_label(m) for m in modes], caption)
    fig.legend(handles=[Patch(color=MODE_STYLE[m]["color"], label=legend_label(m)) for m in modes],
               loc="lower center", ncol=ncol, frameon=False, bbox_to_anchor=(0.5, legend_y))
    fig.text(0.5, 0.012, caption, ha="center", fontsize=7)
    finish(fig, f"Bypass-eligible share at the largest budget ({budget_label(largest)})",
           directory, "bypass-eligible-share", formats, bottom=bottom)


def plot_tracking_bits(rows, workloads, grant, directory, formats):
    factors = sorted({number(r, "budget_factor") for r in rows if r["budget_factor"] != ""}, reverse=True)
    fig, axes = panel_grid(workloads)
    width = 0.27
    for ax, workload in zip(axes, workloads):
        for shift, mode in zip((-width, 0, width), DIRECTORY_MODES):
            for position, factor in enumerate(factors):
                row = next((r for r in rows if r["workload"] == workload and r["mode"] == mode
                            and r["read_grant"] == grant and r["budget_factor"] != ""
                            and number(r, "budget_factor") == factor), None)
                if row is not None:
                    ax.bar(position + shift, number(row, "tracking_bits"), width,
                           color=MODE_STYLE[mode]["color"])
        ax.set_xticks(range(len(factors)), [budget_label(f) for f in factors], fontsize=8)
        ax.set_title(workload, fontsize=10)
        ax.set_xlabel("budget", fontsize=8)
        ax.set_ylabel("tracking bits", fontsize=8)
        ax.grid(axis="y", alpha=0.3)
    mode_legend(fig, DIRECTORY_MODES)
    fig.text(0.5, 0.012, "Provisioned storage of the active directory tables; similar bars "
             "within a budget mean the modes are compared at equal storage.", ha="center", fontsize=8)
    finish(fig, "Tracking bits by mode and budget", directory, "tracking-bits", formats)


def geometric_mean(values):
    return math.exp(sum(math.log(v) for v in values) / len(values))


def plot_storage(rows, workloads, grant, directory, formats):
    """Coherence-caused misses relative to line mode at x1 against the bits a configuration
    uses: tracking bits plus all agents' bypass tables, charged to the budget or not, so the
    equal-storage modes sit at about the budget. One point per mode, budget and region size;
    the first panel is the geometric mean over the workloads that are not adversarial, the
    rest one workload each. The points also go to storage-vs-misses.csv. Draws nothing and
    returns False without line mode at budget factor 1."""
    reference = {r["workload"]: number(r, "coherence_caused_misses_per_1k_median") for r in rows
                 if r["mode"] == "line" and r["read_grant"] == grant and r["budget_factor"] != ""
                 and number(r, "budget_factor") == 1}
    if not reference:
        return False
    workloads = [w for w in workloads if w in reference]
    adversarial = [w for w in workloads if any(r["workload"] == w and r.get("pattern") == ADVERSARIAL_PATTERN
                                               for r in rows)]
    averaged = [w for w in workloads if w not in adversarial]

    def ratio(row):
        return (max(number(row, "coherence_caused_misses_per_1k_median"), MISS_FLOOR)
                / max(reference[row["workload"]], MISS_FLOOR))

    # curves: (mode, region size) -> budget factor -> bits and ratios; flat: mode without a
    # budget -> workload -> ratio.
    curves, flat = {}, {}
    for row in rows:
        if row["workload"] not in reference or row["read_grant"] not in ("", grant):
            continue
        if row["mode"] in NO_BUDGET_MODES:
            flat.setdefault(row["mode"], {})[row["workload"]] = ratio(row)
        else:
            point = curves.setdefault((row["mode"], row.get("region_lines", "")), {}).setdefault(
                number(row, "budget_factor"), {"bits": set(), "ratios": {}})
            point["bits"].add(number(row, "tracking_bits") + number(row, "bypass_table_bits"))
            point["ratios"][row["workload"]] = ratio(row)
    if any(len(p["bits"]) > 1 for points in curves.values() for p in points.values()):
        raise ValueError("a mode's bits differ between workloads at one budget; the storage figure needs "
                         "one base config")
    sizes = sorted({size for _, size in curves if size != ""}, key=int)
    if len(sizes) > len(SIZE_STYLES):
        raise ValueError(f"the storage figure has line styles for {len(SIZE_STYLES)} region sizes, not {len(sizes)}")
    size_style = dict(zip(sizes, SIZE_STYLES))
    modes = list(dict.fromkeys(mode for mode, _ in curves))
    table = []
    fig, axes = panel_grid(["geometric mean"] + workloads)
    for ax, panel in zip(axes, [None] + workloads):
        for (mode, size), points in curves.items():
            xs, ys = [], []
            for factor, point in sorted(points.items()):
                ratios = point["ratios"]
                if panel is None and all(w in ratios for w in averaged):
                    xs.append(min(point["bits"]))
                    ys.append(geometric_mean([ratios[w] for w in averaged]))
                    table.append({"mode": mode, "region_lines": size, "budget_factor": factor, "bits_used": xs[-1],
                                  "geometric_mean_ratio": ys[-1], "workloads": len(averaged),
                                  **{w: ratios.get(w, "") for w in workloads}})
                elif panel in ratios:
                    xs.append(min(point["bits"]))
                    ys.append(ratios[panel])
            style = MODE_STYLE[mode]
            ax.plot(xs, ys, color=style["color"], marker=style["marker"], markersize=4,
                    linestyle=size_style.get(size, style.get("linestyle", "-")))
        shown = averaged if panel is None else [panel]
        for mode, ratios in flat.items():
            if all(w in ratios for w in shown):
                ax.axhline(geometric_mean([ratios[w] for w in shown]), color=MODE_STYLE[mode]["color"],
                           linestyle="--", linewidth=1)
        ax.axhline(1, color="#999999", linewidth=0.8)
        ax.set_xscale("log")
        ax.set_yscale("log")
        title = ("geometric mean over workloads" if panel is None
                 else panel + (" (adversarial)" if panel in adversarial else ""))
        ax.set_title(title, fontsize=10)
        ax.set_xlabel("bits used (tracking + bypass tables)", fontsize=8)
        ax.set_ylabel("coherence-caused misses\nrelative to line at x1", fontsize=8)
        ax.grid(alpha=0.3, which="both")
    extra = [Line2D([], [], color="#555555", linestyle=size_style[s], label=f"R = {s}") for s in sizes]
    extra += [Line2D([], [], color=MODE_STYLE[mode]["color"], linestyle="--", label=mode) for mode in flat]
    mode_legend(fig, modes, extra, ncol=min(6, len(modes) + len(extra)))
    left_out = [f"adversarial {', '.join(adversarial)}"] if adversarial else []
    for mode, ratios in flat.items():
        if not all(w in ratios for w in averaged):
            left_out.append(f"{mode}'s mean has no {', '.join(w for w in averaged if w not in ratios)} "
                            f"(no {mode} run), so it is drawn only in panels it covers")
    caption = textwrap.fill(
        f"Medians over seeds of coherence-caused misses per 1,000 records, each floored at {MISS_FLOOR:g} "
        "(numerator and denominator) so that a workload whose line mode at x1 has none stays defined, over line "
        f"mode's at budget factor 1. The mean covers {len(averaged)} workloads"
        + (f"; not in it: {'; '.join(left_out)}" if left_out else "") + ". Bits used: the budget, within one "
        "set, for equal-storage modes; the budget plus all agents' bypass tables or region buffers for the modes that keep them outside it.", 160)
    fig.text(0.5, 0.012, caption, ha="center", fontsize=7)
    finish(fig, "Coherence-caused misses vs. storage", directory, "storage-vs-misses", formats, bottom=0.13)
    with open(directory / "storage-vs-misses.csv", "w", newline="") as handle:
        writer = csv.DictWriter(handle, list(table[0]) if table else ["mode"], lineterminator="\n")
        writer.writeheader()
        writer.writerows(table)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("results", type=Path, help="results/<experiment> folder holding summary.csv")
    parser.add_argument("--out", type=Path, help="figure folder (default: <results>/plots)")
    parser.add_argument("--read-grant", help="read grant to plot; needed when the summary has several")
    parser.add_argument("--miss-budget", type=float, default=1.0,
                        help="budget factor for the miss-cause figure (default 1)")
    parser.add_argument("--svg", action="store_true", help="also write SVG files")
    parser.add_argument("--region-lines", type=int,
                        help="region size for every figure but the storage one; needed when the summary has several")
    args = parser.parse_args()
    out = args.out or args.results / "plots"
    formats = ("png", "svg") if args.svg else ("png",)
    global LABEL
    try:
        all_rows, columns = read_summary(args.results / "summary.csv")
        all_rows = [r for r in all_rows if r["mode"] not in SWITCH_MODES]
        LABEL = data_label(all_rows)
        grant = choose_read_grant(all_rows, args.read_grant)
        rows = at_region_lines(all_rows, choose_region_lines(all_rows, args.region_lines))
        workloads = list(dict.fromkeys(r["workload"] for r in rows))
        out.mkdir(parents=True, exist_ok=True)
        check_modes(all_rows)
        for family in FAMILIES:
            plot_misses_vs_budget(family, rows, workloads, grant, out, formats)
        plot_smallest_sufficient(rows, workloads, grant, out, formats)
        plot_miss_causes(rows, columns, workloads, grant, args.miss_budget, out, formats)
        plot_bypass_share(rows, workloads, grant, out, formats)
        plot_tracking_bits(rows, workloads, grant, out, formats)
        if not plot_storage(all_rows, workloads, grant, out, formats):
            print("no storage figure: the summary has no line mode at budget factor 1")
    except (OSError, ValueError) as error:
        sys.exit(f"plot_results.py: {error}")
    print(f"wrote figures to {out}")


if __name__ == "__main__":
    main()
