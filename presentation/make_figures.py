"""Draw the three results-slide figures from saved `make compare` summaries.

Reads summary.csv from a headline experiment and a real-traces experiment and
writes slide-sized PNGs. Every mode keeps one colour across all three figures.

    .venv/bin/python presentation/make_figures.py \
        --headline ~/claude-scratch/ee544/ovn23/final/headline \
        --real ~/claude-scratch/ee544/ovn23/final/real-traces
"""

import argparse
import csv
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.ticker import FixedLocator, NullLocator  # noqa: E402

MISSES = "coherence_caused_misses_per_1k_median"
BUDGETS = ["x1", "x0.5", "x0.25"]
BUDGET_LABELS = {"x2": "2×", "x1": "1×", "x0.5": "0.5×", "x0.25": "0.25×"}
# The results doc's storage-figure rule: floor both sides of the ratio so a
# workload with no misses in line mode at x1 stays defined.
FLOOR = 0.1

# Light-mode categorical palette from the dataviz skill's reference instance.
# Sectored is the result slide 2 is about, so it gets a strong hue (violet),
# not the low-contrast yellow.
STYLE = {
    "line": ("Line", "#2a78d6", "o"),
    "region": ("Region", "#eb6834", "s"),
    "dual": ("Dual", "#1baf7a", "^"),
    "region_sectored": ("Sectored region", "#6250d6", "D"),
    "dual_pool": ("Dual, shared pool", "#e87ba4", "v"),
    "dual_bypass": ("Dual, owner bypass", "#eda100", "P"),
}
# Short names for labels on the plot; the legend carries the full names.
SHORT = {"line": "Line", "region": "Region", "dual": "Dual", "region_sectored": "Sectored",
         "dual_pool": "Pool", "dual_bypass": "Bypass"}
SOFTWARE_COLOR = "#52514e"
TEXT = "#0b0b0b"
TEXT_SECONDARY = "#52514e"
GRID = "#e4e3df"


def setup_matplotlib():
    plt.rcParams.update({
        "font.size": 14,
        "axes.titlesize": 16,
        "axes.titleweight": "semibold",
        "axes.labelsize": 14,
        "axes.edgecolor": GRID,
        "axes.labelcolor": TEXT_SECONDARY,
        "axes.spines.top": False,
        "axes.spines.right": False,
        "axes.grid": True,
        "axes.grid.axis": "y",
        "axes.axisbelow": True,
        "grid.color": GRID,
        "grid.linewidth": 1,
        "xtick.color": TEXT_SECONDARY,
        "ytick.color": TEXT_SECONDARY,
        "text.color": TEXT,
        "legend.frameon": False,
        "figure.facecolor": "white",
        "savefig.facecolor": "white",
    })


def load(experiment_dir):
    """Return {(workload, mode, budget): median misses per 1,000 records}."""
    table = {}
    with open(Path(experiment_dir) / "summary.csv") as f:
        for row in csv.DictReader(f):
            table[(row["workload"], row["mode"], row["budget"])] = float(row[MISSES])
    return table


def end_labels(ax, ends, x, min_gap, log=False):
    """Name each series at its last point; series that end too close share one label."""
    ends = sorted(ends, key=lambda e: e[1])
    groups = []
    for name, y in ends:
        position = math.log10(y) if log else y
        if groups and position - groups[-1]["position"] < min_gap:
            groups[-1]["names"].append(name)
        else:
            groups.append({"names": [name], "position": position, "y": y})
    for group in groups:
        ax.annotate(" & ".join(group["names"]), (x, group["y"]), xytext=(10, 0),
                    textcoords="offset points", va="center", fontsize=13, color=TEXT)


def footnote(fig, text):
    fig.text(0.01, 0.01, text, fontsize=11, color=TEXT_SECONDARY, ha="left", va="bottom")


def legend_row(fig, modes, extra=()):
    handles = [plt.Line2D([], [], color=STYLE[m][1], marker=STYLE[m][2], lw=2, ms=8,
                          label=STYLE[m][0]) for m in modes]
    handles += list(extra)
    fig.legend(handles=handles, loc="upper center", ncol=len(handles),
               bbox_to_anchor=(0.5, 1.0), fontsize=13, handlelength=2)


def modes_figure(headline, out):
    """Slide 1: line, region and dual on three workloads that each tell one story."""
    panels = [
        ("gemm-headline", "gemm: coarse reach wins"),
        ("bulk_shared-headline", "bulk_shared: fine-grain wins"),
        ("flag_queue-headline", "flag_queue: dual's split fails"),
    ]
    modes = ["line", "region", "dual"]
    fig, axes = plt.subplots(1, 3, figsize=(13.33, 5.2))
    xs = range(len(BUDGETS))
    for ax, (workload, title) in zip(axes, panels):
        top = max(headline[(workload, m, b)] for m in modes for b in BUDGETS)
        ends = []
        for mode in modes:
            name, color, marker = STYLE[mode]
            ys = [headline[(workload, mode, b)] for b in BUDGETS]
            # clip_on=False keeps a series at exactly 0 visible above the axis line.
            ax.plot(xs, ys, color=color, marker=marker, lw=2, ms=8, clip_on=False, zorder=3,
                    markeredgecolor="white", markeredgewidth=2, solid_capstyle="round")
            ends.append((SHORT[mode], ys[-1]))
        end_labels(ax, ends, xs[-1], min_gap=0.07 * top)
        ax.set_title(title, loc="left")
        ax.set_xticks(list(xs), [BUDGET_LABELS[b] for b in BUDGETS])
        ax.set_xlim(-0.15, len(BUDGETS) - 1 + 0.75)
        ax.set_ylim(0, top * 1.12)
        ax.set_xlabel("directory storage")
    axes[0].set_ylabel("coherence-caused misses\nper 1,000 accesses")
    legend_row(fig, modes)
    footnote(fig, "Synthetic traces, model only. Storage is a fraction of line mode with one "
                  "entry per cached line; every mode gets the same bits. Median over seeds.")
    fig.tight_layout(rect=(0, 0.05, 1, 0.92))
    fig.savefig(out, dpi=200)
    plt.close(fig)


def geometric_mean_ratio(headline, mode, budget):
    workloads = sorted({w for (w, m, b) in headline if m == "line" and b == "x1"})
    logs = []
    for workload in workloads:
        value = max(headline[(workload, mode, budget)], FLOOR)
        reference = max(headline[(workload, "line", "x1")], FLOOR)
        logs.append(math.log(value / reference))
    return math.exp(sum(logs) / len(logs)), len(workloads)


def variants_figure(headline, out):
    """Slide 2: the variants against line and plain dual, averaged over workloads."""
    modes = ["line", "dual", "dual_pool", "region_sectored", "dual_bypass"]
    fig, ax = plt.subplots(figsize=(13.33, 5.6))
    xs = range(len(BUDGETS))
    ends = []
    for mode in modes:
        name, color, marker = STYLE[mode]
        ys = [geometric_mean_ratio(headline, mode, b)[0] for b in BUDGETS]
        ax.plot(xs, ys, color=color, marker=marker, lw=2, ms=8,
                markeredgecolor="white", markeredgewidth=2, solid_capstyle="round")
        ends.append((SHORT[mode], ys[-1]))
    workload_count = geometric_mean_ratio(headline, "line", "x1")[1]
    ax.set_yscale("log")
    ticks = [1, 2, 5, 10, 20, 50]
    ax.yaxis.set_major_locator(FixedLocator(ticks))
    ax.yaxis.set_minor_locator(NullLocator())
    ax.set_yticklabels([f"{t}×" for t in ticks])
    ax.set_ylim(0.8, 50)
    end_labels(ax, ends, xs[-1], min_gap=0.09, log=True)
    ax.set_xticks(list(xs), [BUDGET_LABELS[b] for b in BUDGETS])
    ax.set_xlim(-0.1, len(BUDGETS) - 1 + 0.55)
    ax.set_xlabel("directory storage")
    ax.set_ylabel("misses relative to\nline mode at full storage")
    legend_row(fig, modes)
    footnote(fig, f"Synthetic traces, model only. Geometric mean over {workload_count} workloads of "
                  "coherence-caused misses / line mode's at 1×, both floored at 0.1 per 1,000.\n"
                  "Bypass tables are outside the budget. Lazy merge is omitted: it is within "
                  "1.3 misses per 1,000 of dual in nearly every cell.")
    fig.tight_layout(rect=(0, 0.09, 1, 0.92))
    fig.savefig(out, dpi=200)
    plt.close(fig)


def real_traces_figure(real, out):
    """Slide 3: the two real-program traces, bars per mode, software as a reference line."""
    panels = [
        ("gemm_pipeline-scalesim", "gemm_pipeline"),
        ("llama_decode-scalesim", "llama_decode"),
    ]
    modes = ["line", "region", "region_sectored", "dual", "dual_pool"]
    # 2x is kept so the slide shows where coarse tracking starts to matter:
    # with headroom every mode ties.
    budgets = ["x2", "x1", "x0.5"]
    bar = 0.17
    fig, axes = plt.subplots(1, 2, figsize=(13.33, 5.4))
    for ax, (workload, title) in zip(axes, panels):
        top = max(real[(workload, m, b)] for m in modes for b in budgets)
        for group, budget in enumerate(budgets):
            ys = [real[(workload, m, budget)] for m in modes]
            xs = [group + (i - (len(modes) - 1) / 2) * bar for i in range(len(modes))]
            # A white edge leaves the surface gap between touching bars.
            ax.bar(xs, ys, width=bar, color=[STYLE[m][1] for m in modes],
                   edgecolor="white", linewidth=2)
            # Label only the bars that stand out; a group that ties gets one label.
            smallest = min(ys)
            standouts = [(x, y) for x, y in zip(xs, ys) if y > 1.5 * smallest]
            for x, y in standouts:
                ax.annotate(f"{y:.3g}", (x, y), xytext=(0, 3), textcoords="offset points",
                            ha="center", va="bottom", fontsize=11, color=TEXT)
            if not standouts:
                ax.annotate(f"all ≈ {sum(ys) / len(ys):.2g}", (group, max(ys)), xytext=(0, 6),
                            textcoords="offset points", ha="center", va="bottom",
                            fontsize=12, color=TEXT)
        software = real[(workload, "software", "")]
        ax.axhline(software, color=SOFTWARE_COLOR, lw=1.5, ls=(0, (5, 3)))
        ax.set_title(f"{title}   software: {software:.3g}", loc="left")
        ax.set_xticks(range(len(budgets)), [BUDGET_LABELS[b] for b in budgets])
        ax.set_xlim(-0.5, len(budgets) - 0.5)
        ax.set_ylim(0, top * 1.12)
        ax.set_xlabel("directory storage")
    axes[0].set_ylabel("coherence-caused misses\nper 1,000 accesses")
    software_key = plt.Line2D([], [], color=SOFTWARE_COLOR, lw=1.5, ls=(0, (5, 3)),
                              label="Software (no directory)")
    handles = [matplotlib.patches.Patch(color=STYLE[m][1], label=STYLE[m][0]) for m in modes]
    fig.legend(handles=handles + [software_key], loc="upper center", ncol=6,
               bbox_to_anchor=(0.5, 1.0), fontsize=13)
    footnote(fig, "Real programs (a 32 × 32 GEMM; llama2.c stories260K decode): CPU side traced "
                  "with Valgrind, accelerator side modeled by SCALE-Sim.\nModel only, one run per "
                  "mode, whole trace. 1× = one entry per "
                  "cached line (128, 4-way). Below 1× an inclusive line directory must evict "
                  "lines the caches still hold.")
    fig.tight_layout(rect=(0, 0.09, 1, 0.92))
    fig.savefig(out, dpi=200)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--headline", required=True, help="headline experiment directory")
    parser.add_argument("--real", required=True, help="real-traces experiment directory")
    parser.add_argument("--out", default=Path(__file__).parent / "figures",
                        help="output directory (default: presentation/figures)")
    args = parser.parse_args()
    setup_matplotlib()
    out = Path(args.out)
    headline = load(args.headline)
    modes_figure(headline, out / "slide-modes.png")
    variants_figure(headline, out / "slide-variants.png")
    real_traces_figure(load(args.real), out / "slide-real-traces.png")
    for mode in ["line", "region", "dual", "dual_pool", "region_sectored", "dual_bypass"]:
        ratios = [geometric_mean_ratio(headline, mode, b)[0] for b in BUDGETS]
        print(mode, " ".join(f"{r:.2f}" for r in ratios))


if __name__ == "__main__":
    main()
