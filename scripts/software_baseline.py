#!/usr/bin/env python3
"""Software mode as a best-case baseline: cost differences and break-even k* from saved raw.csv files.

usage: software_baseline.py [--coefficients FILE.yml] [--handoff-lines FILE.csv] [--scan-cycles N]
                            [--csv FILE.csv] [--cohmeleon-csv FILE.csv] [--out FILE.md] RAW.csv [RAW.csv ...]

Reads compare_modes.py raw.csv files only (no model run) and prices every row with
latency_estimate.py's cost model. Software mode is a best-case baseline, a programmer who
places every handoff exactly; nothing here says which design is better.

Per cell (experiment, workload, software variant, read grant, budget, region size) and seed:

- Coefficient-free differences per READ/WRITE, software minus the best base hardware mode
  (the cheapest of line, region and dual at the base coefficients; for software_uncached,
  of line_uncached, region_uncached and dual_uncached; for software_mixed, of line_mixed,
  region_mixed and dual_mixed) and minus line (line_uncached, line_mixed):
  messages, memory line reads and writes, directory lookups, payload bytes; and the
  software row's handoff ops, flushed and invalidated lines per READ/WRITE.
- H_sw, B, C_unit and k* = (B - H_sw) / C_unit, all per READ/WRITE and modeled: H_sw is
  software's cost without the maintenance k* scales, B the best base hardware mode's,
  C_unit that maintenance at the base coefficients. Software's modeled cost equals B when
  its maintenance costs k* times the base coefficients. k* <= 0 means software has no
  modeled lead before maintenance. Blank when C_unit is 0.
- Two charges. old: software alone pays C = handoffs x c_handoff + flushes x c_flush +
  invalidations x c_invalidate, all scaled by k*. new: every mode pays c_handoff per
  HANDOFF for the synchronization, so it cancels in k*, and k* scales software's flushes,
  invalidations and, with --handoff-lines, c_scan per line its HANDOFFs cover.
- Two cost models. serial: every message on the requester's path, as in the RTL.
  critical: Commit, CommitAck, MemAck and ReleaseAck off the path, a bound for a
  directory whose requester proceeds at the grant, not this machine.
- k*'s least and greatest value over the joint grid (message, memory and lookup
  coefficients each x0.5, x1, x2; B re-picked at each point), and k* at the published
  points of the coefficient file: c_handoff 1200, c_flush and c_invalidate together at
  35 and at 50, and the accelerator link factor k = 3-6 (blank for rows saved before
  the accelerator link counters).
- Per-coefficient break-evens (new charge, serial, maintenance at its coefficients):
  each value of one coefficient, others at base, where software's modeled cost equals
  the best base hardware mode's.

Seeds are summarized as median and range in --out. The Cohmeleon-form table (Zuckerman
et al., MICRO 2021) normalizes every mode to software_uncached of the same workload and
seed, as a pair (modeled cycles, memory line reads + writes), new charge, base
coefficients, with the geometric mean over workloads of each workload's seed median.

The experiment of a raw.csv is its directory name up to any "--", less a trailing seed
"-s<N>", so the chunks of one comparison join and different comparisons never do.
"""

import argparse
import csv
import io
import math
from pathlib import Path
import re
import statistics
import sys

import latency_estimate as le

# The hardware modes each software variant is compared with, line first: the same accelerator
# setting, so a variant whose accelerator has no cache meets hardware whose accelerator has none.
BASE_MODES = {"software": ("line", "region", "dual"),
              "software_uncached": ("line_uncached", "region_uncached", "dual_uncached"),
              "software_mixed": ("line_mixed", "region_mixed", "dual_mixed")}
REFERENCE_MODE = "software_uncached"
# The closing messages of a transaction and the link each crosses: off the requester's
# path in the critical-path cost model.
CLOSING_MESSAGES = {"Commit": "cache_to_directory", "CommitAck": "directory_to_cache",
                    "MemAck": "memory_to_directory", "ReleaseAck": "directory_to_cache"}
GRID_GROUPS = {"messages": tuple(f"{link}_message_cycles" for link in le.LINKS),
               "memory": ("memory_read_cycles", "memory_write_cycles"),
               "lookups": ("directory_lookup_cycles",)}
GRID_FACTORS = (0.5, 1, 2)
# The coefficient file's published (cross-platform) sweep points, by column name.
PUBLISHED_POINTS = {"handoff1200": {"software_handoff_cycles": 1200},
                    "maint35": {"software_flush_cycles": 35, "software_invalidate_cycles": 35},
                    "maint50": {"software_flush_cycles": 50, "software_invalidate_cycles": 50}}
CHARGES = ("old", "new")
PATHS = ("serial", "critical")
# Coefficient-free counters: column name and the raw.csv columns summed.
DIFFERENCES = {"messages": [f"traffic_by_link.{link}.messages" for link in le.LINKS],
               "memory_line_reads": ["memory_line_reads"],
               "memory_line_writes": ["memory_line_writes"],
               "lookups": ["directory_demand_lookups", "directory_release_lookups"],
               "payload_bytes": [f"traffic_by_link.{link}.payload_bytes" for link in le.LINKS]}
SOFTWARE_COUNTS = {"handoff_ops": "handoff_ops", "flushed_lines": "dirty_writeback_lines.software",
                   "invalidated_lines": "invalidated_lines.software"}
CELL_COLUMNS = ("experiment", "workload", "variant", "read_grant", "budget", "region_lines")
LABEL = ("Modeled, model only. Software mode is a "
         "best-case baseline (handoffs placed exactly). " + le.ASSUMPTION)


def experiment_name(path):
    name = Path(path).resolve().parent.name.split("--")[0]
    return re.sub(r"-s\d+$", "", name)


def operations(row):
    return row["read_ops"] + row["write_ops"]


def closing_cycles(row, values):
    """Cycles of the closing messages, summed over every cause column the row has."""
    total = 0
    for opcode, link in CLOSING_MESSAGES.items():
        prefix = f"traffic_by_opcode.{opcode}."
        total += values[f"{link}_message_cycles"] * sum(
            v for c, v in row.items() if c.startswith(prefix) and c.endswith(".messages"))
    return total


def priced(row, values, charge, path, scan_lines=0, scan_cycles=0):
    """(fixed, scaled) cycles per READ/WRITE: what the row pays as is, and the software
    maintenance k* scales. Hardware base modes have no scaled part."""
    if charge == "new":
        values_c = dict(values, software_handoff_cycles=0)
    else:
        values_c = values
    cycles = le.counter_components(row, row["mode"], values_c)
    scaled = cycles.pop("software maintenance (C)")
    fixed = sum(cycles.values())
    if path == "critical":
        fixed -= closing_cycles(row, values)
    if charge == "new":
        fixed += values["software_handoff_cycles"] * row["handoff_ops"]
        if row["mode"] in le.SOFTWARE_MODES:
            scaled += scan_cycles * scan_lines
    ops = operations(row)
    return fixed / ops, scaled / ops


def link_extra(row, values, k):
    """Added cycles per READ/WRITE at accelerator link factor k, or None before the counters."""
    with_link = le.link_cycles_per_op(row, values, k, 0)
    if with_link is None:
        return None
    return with_link - sum(le.counter_components(row, row["mode"], values).values()) / operations(row)


def break_even(software, hardware, values, charge, path, scan, link_k=1):
    """{"H_sw", "B", "C_unit", "kstar", "best_mode", "kstar_line"} at one coefficient setting,
    or None when a link factor is asked of a row without the link counters."""
    def total(row):
        fixed, scaled = priced(row, values, charge, path, *scan(row))
        if link_k != 1:
            extra = link_extra(row, values, link_k)
            if extra is None:
                return None
            fixed += extra
        return fixed, scaled
    sw = total(software)
    hw = {mode: total(row) for mode, row in hardware.items()}
    if sw is None or any(v is None for v in hw.values()):
        return None
    best_mode = min(hw, key=lambda m: sum(hw[m]))
    h_sw, c_unit = sw
    b = sum(hw[best_mode])
    line_mode = BASE_MODES[software["mode"]][0]
    line = sum(hw[line_mode]) if line_mode in hw else None
    return {"H_sw": h_sw, "B": b, "C_unit": c_unit, "best_mode": best_mode,
            "kstar": (b - h_sw) / c_unit if c_unit else None,
            "kstar_line": (line - h_sw) / c_unit if c_unit and line is not None else None}


def grid_settings(base):
    settings = []
    for fm in GRID_FACTORS:
        for fr in GRID_FACTORS:
            for fl in GRID_FACTORS:
                values = dict(base)
                for factor, group in zip((fm, fr, fl), GRID_GROUPS.values()):
                    for name in group:
                        values[name] = base[name] * factor
                settings.append(values)
    return settings


def coefficient_break_evens(software, hardware, base, scan):
    """Per coefficient, the values (>= 0) where software's modeled cost per READ/WRITE equals the
    best base hardware mode's: new charge, serial, maintenance at its coefficients. Every cost is
    linear in each coefficient, so each mode is a line in it and the crossings are exact."""
    out = {}
    for name in le.COEFFICIENTS:
        def cost(row, x):
            return sum(priced(row, dict(base, **{name: x}), "new", "serial", *scan(row)))
        lines = {key: (cost(row, 0), cost(row, 1) - cost(row, 0))
                 for key, row in [("software", software), *hardware.items()]}
        a_sw, b_sw = lines.pop("software")
        crossings = set()
        for a, b in lines.values():
            if b != b_sw:
                x = (a_sw - a) / (b - b_sw)
                best = min(a2 + b2 * x for a2, b2 in lines.values())
                if x >= 0 and math.isclose(a_sw + b_sw * x, best, rel_tol=1e-9, abs_tol=1e-9):
                    crossings.add(round(x, 6))
        out[name] = "; ".join(f"{x:.4g}" for x in sorted(crossings)) or "none"
    return out


def differences(software, other):
    ops = operations(software)
    return {name: (sum(software[c] for c in columns) - sum(other[c] for c in columns)) / ops
            for name, columns in DIFFERENCES.items()}


def index_rows(paths):
    """Per experiment: software rows by (workload, seed, mode), hardware rows by
    (workload, seed, mode, read_grant, budget, region_lines). Repeats are refused."""
    experiments = {}
    for path in paths:
        name = experiment_name(path)
        software, hardware = experiments.setdefault(name, ({}, {}))
        for row in le.read_raw_csv(path):
            row["region_lines"] = str(row.get("region_lines", ""))
            row["seed"] = str(row["seed"])
            if row["mode"] in le.SOFTWARE_MODES:
                key, table = (row["workload"], row["seed"], row["mode"]), software
            else:
                key = (row["workload"], row["seed"], row["mode"], row["read_grant"], row["budget"],
                       row["region_lines"])
                table = hardware
            if key in table:
                raise ValueError(f"{path}: experiment {name} has two rows for {key}")
            table[key] = row
    return experiments


def cells(experiments):
    """Yield (cell, seed, software row, {base mode: row}) for every software row and every
    read grant, budget and region size its experiment ran a base mode at, on the same trace.
    Line has no region size, so it joins each one."""
    for name, (software, hardware) in experiments.items():
        for (workload, seed, variant), sw_row in sorted(software.items()):
            modes = BASE_MODES[variant]
            settings = {}
            for (w, s, mode, grant, budget, regions) in hardware:
                if w == workload and s == seed and mode in modes:
                    settings.setdefault((grant, budget), set()).add(regions)
            for (grant, budget), region_sizes in sorted(settings.items()):
                for regions in sorted(region_sizes - {""}, key=int) or [""]:
                    base = {}
                    for mode in modes:
                        row = hardware.get((workload, seed, mode, grant, budget,
                                            "" if mode == modes[0] else regions))
                        if row is not None:
                            if row["trace_sha256"] != sw_row["trace_sha256"]:
                                raise ValueError(f"{name} {workload} seed {seed}: {mode} and "
                                                 f"{variant} replayed different traces")
                            base[mode] = row
                    if operations(sw_row):
                        yield (name, workload, variant, grant, budget, regions), seed, sw_row, base


def seed_record(cell, seed, software, hardware, coefficients, link_points, scan):
    base = {name: entry["value"] for name, entry in coefficients.items()}
    record = dict(zip(CELL_COLUMNS, cell), seed=seed, synthetic=software.get("synthetic", ""))
    primary = break_even(software, hardware, base, "new", "serial", scan)
    record["best_mode"] = primary["best_mode"]
    for target, row in (("best", hardware[primary["best_mode"]]),
                        ("line", hardware.get(BASE_MODES[software["mode"]][0]))):
        for name, value in (differences(software, row) if row else {n: None for n in DIFFERENCES}).items():
            record[f"diff_{target}_{name}"] = value
    for name, column in SOFTWARE_COUNTS.items():
        record[f"software_{name}"] = software[column] / operations(software)
    grid = grid_settings(base)
    for charge in CHARGES:
        for path in PATHS:
            tag = f"{charge}_{path}"
            result = break_even(software, hardware, base, charge, path, scan)
            for key in ("H_sw", "B", "C_unit", "kstar", "kstar_line"):
                record[f"{key}_{tag}"] = result[key]
            ks = [break_even(software, hardware, values, charge, path, scan)["kstar"] for values in grid]
            ks = [k for k in ks if k is not None]
            record[f"kstar_grid_min_{tag}"] = min(ks, default=None)
            record[f"kstar_grid_max_{tag}"] = max(ks, default=None)
        for point, changes in PUBLISHED_POINTS.items():
            record[f"kstar_{charge}_{point}"] = break_even(
                software, hardware, dict(base, **changes), charge, "serial", scan)["kstar"]
        for k in link_points:
            result = break_even(software, hardware, base, charge, "serial", scan, link_k=k)
            record[f"kstar_{charge}_link_k{k}"] = result["kstar"] if result else None
    for name, value in coefficient_break_evens(software, hardware, base, scan).items():
        record[f"break_even_{name}"] = value
    return record


def cohmeleon_rows(experiments, coefficients, scan):
    """One row per mode row with a software_uncached row of the same workload and seed: its
    modeled cycles (new charge, serial and critical) and memory accesses over the reference's."""
    base = {name: entry["value"] for name, entry in coefficients.items()}
    out = []
    for name, (software, hardware) in experiments.items():
        for (workload, seed, mode), reference in sorted(software.items()):
            if mode != REFERENCE_MODE:
                continue
            rows = [r for (w, s, _), r in software.items() if w == workload and s == seed]
            rows += [r for (w, s, *_), r in hardware.items() if w == workload and s == seed]
            ref_memory = reference["memory_line_reads"] + reference["memory_line_writes"]
            ref_cycles = {p: sum(priced(reference, base, "new", p, *scan(reference))) for p in PATHS}
            for row in rows:
                if not operations(row):
                    continue
                memory = row["memory_line_reads"] + row["memory_line_writes"]
                out.append({"experiment": name, "workload": workload, "seed": seed,
                            "synthetic": reference.get("synthetic", ""), "mode": row["mode"],
                            "read_grant": row["read_grant"], "budget": row["budget"],
                            "region_lines": row["region_lines"],
                            **{f"cycles_ratio_{p}": sum(priced(row, base, "new", p, *scan(row))) / ref_cycles[p]
                               for p in PATHS},
                            "memory_ratio": memory / ref_memory if ref_memory else None})
    return out


def geometric_mean(values):
    values = [v for v in values if v is not None]
    if not values or min(values) <= 0:
        return None
    return math.exp(sum(math.log(v) for v in values) / len(values))


def number(value):
    return "" if value is None else f"{value:.3g}"


def spread(values):
    """Median and range over seeds: "m" for one seed, "m [lo, hi]" otherwise; blanks dropped."""
    values = [v for v in values if v is not None]
    if not values:
        return "n/a"
    if len(values) == 1:
        return number(values[0])
    return f"{number(statistics.median(values))} [{number(min(values))}, {number(max(values))}]"


def table(head, rows):
    lines = ["| " + " | ".join(head) + " |", "|" + " --- |" * len(head)]
    lines += ["| " + " | ".join(str(c) for c in row) + " |" for row in rows]
    return lines


def markdown(records, cohmeleon, coefficients, scan_note, inputs):
    grouped = {}
    for record in records:
        grouped.setdefault(tuple(record[c] for c in CELL_COLUMNS), []).append(record)
    kinds = {r["workload"]: r["synthetic"] for r in records}
    kinds.update({r["workload"]: r["synthetic"] for r in cohmeleon})
    real = sorted(w for w, s in kinds.items() if s is False)
    unlabeled = sorted(w for w, s in kinds.items() if s not in (True, False))
    workloads = "Workloads: synthetic"
    if real:
        workloads += " except the real traces " + ", ".join(real)
    if unlabeled:
        workloads += "; no synthetic column for " + ", ".join(unlabeled)
    text = ["# Software as a best-case baseline: cost differences and break-even k*", "",
            LABEL + " " + workloads + ".", "",
            "Inputs (experiment = directory name up to `--`, less `-s<N>`):", ""]
    text += [f"- `{path}`" for path in inputs]
    text += ["", "Base coefficients: " + ", ".join(f"{n} {e['value']}" for n, e in coefficients.items())
             + ". " + scan_note, "",
             "Each value is the median over seeds with the range in brackets; seeds = runs in the cell. "
             "B is the cheapest of line, region and dual (new charge, serial, base; for "
             "software_uncached, of their `_uncached` modes, and `line` columns use line_uncached; for "
             "software_mixed, of their `_mixed` modes, and `line` columns use line_mixed); "
             "`best` names it in the most seeds. k* < 1: at the base maintenance coefficients "
             "software's modeled cost is above B. k* <= 0: software has no modeled lead even before "
             "maintenance. n/a: no software maintenance to scale (C_unit 0).", "",
             "## Coefficient-free differences per READ/WRITE (software minus the best base mode)", ""]
    head = ["experiment", "workload", "variant", "grant", "budget", "R", "seeds", "best",
            "messages", "mem reads", "mem writes", "lookups", "payload B", "handoffs", "flushed", "invalidated"]
    rows = []
    for cell, group in grouped.items():
        best = max({r["best_mode"] for r in group}, key=[r["best_mode"] for r in group].count)
        rows.append([*cell, len(group), best,
                     *(spread([r[f"diff_best_{n}"] for r in group]) for n in DIFFERENCES),
                     *(spread([r[f"software_{n}"] for r in group]) for n in SOFTWARE_COUNTS)])
    text += table(head, rows)
    text += ["", "## The same, software minus line", ""]
    rows = [[*cell, len(group), *(spread([r[f"diff_line_{n}"] for r in group]) for n in DIFFERENCES)]
            for cell, group in grouped.items()]
    text += table(head[:7] + head[8:13], rows)
    text += ["", "## Break-even k* at the base coefficients", "",
             "old: c_handoff on software only, scaled by k*. new: c_handoff on every mode per HANDOFF "
             "(cancels), k* scales flushes and invalidations (and the scan when priced). serial is "
             "primary; critical takes Commit, CommitAck, MemAck and ReleaseAck off the path.", ""]
    head = ["experiment", "workload", "variant", "grant", "budget", "R", "H_sw", "B", "C_unit old",
            "C_unit new", "k* old serial", "k* old critical", "k* new serial", "k* new critical",
            "k* new serial vs line"]
    rows = [[*cell, spread([r["H_sw_new_serial"] - r["software_handoff_ops"]
                            * coefficients["software_handoff_cycles"]["value"] for r in group]),
             spread([r["B_new_serial"] - r["software_handoff_ops"]
                     * coefficients["software_handoff_cycles"]["value"] for r in group]),
             spread([r["C_unit_old_serial"] for r in group]), spread([r["C_unit_new_serial"] for r in group]),
             *(spread([r[f"kstar_{c}_{p}"] for r in group]) for c in CHARGES for p in PATHS),
             spread([r["kstar_line_new_serial"] for r in group])]
            for cell, group in grouped.items()]
    text += table(head, rows)
    text += ["", "H_sw and B are serial, without any handoff charge; under the new charge both add "
             "handoffs x c_handoff, which cancels.", "",
             "## k* ranges: joint grid and published points", "",
             "Grid: message, memory and lookup coefficients each x0.5, x1, x2 (27 points, B re-picked "
             "at each); least to greatest over the points and the seeds. Published: c_handoff 1200; "
             "c_flush = c_invalidate = 35 and 50; link factor k = 3-6 (n/a before the link counters). "
             "Published points are cross-platform ratios (configs/experiments/latency-coefficients.yml).",
             ""]
    link_keys = sorted({k for r in records for k in r if k.startswith("kstar_new_link_k")})
    head = ["experiment", "workload", "variant", "grant", "budget", "R",
            *(f"grid {c} {p}" for c in CHARGES for p in PATHS),
            "old handoff1200", "old maint35", "old maint50", "new maint35", "new maint50",
            *(k.replace("kstar_new_link_", "new link ") for k in link_keys)]

    def extent(group, low, high):
        lows = [r[low] for r in group if r[low] is not None]
        highs = [r[high] for r in group if r[high] is not None]
        return f"{number(min(lows))} to {number(max(highs))}" if lows else "n/a"
    rows = [[*cell, *(extent(group, f"kstar_grid_min_{c}_{p}", f"kstar_grid_max_{c}_{p}")
                      for c in CHARGES for p in PATHS),
             *(spread([r[k] for r in group]) for k in ("kstar_old_handoff1200", "kstar_old_maint35",
                                                       "kstar_old_maint50", "kstar_new_maint35",
                                                       "kstar_new_maint50", *link_keys))]
            for cell, group in grouped.items()]
    text += table(head, rows)
    text += ["", "## Per-coefficient break-evens (new charge, serial)", "",
             "The value of one coefficient, others at base and maintenance at its coefficients, where "
             "software's modeled cost equals the best base mode's; `none` when they never cross at "
             "a value >= 0. Seed 1, or the lowest seed in the cell.", ""]
    names = [n for n in le.COEFFICIENTS if n != "software_handoff_cycles"]
    head = ["experiment", "workload", "variant", "grant", "budget", "R", *names]
    rows = []
    for cell, group in grouped.items():
        first = min(group, key=lambda r: int(r["seed"]))
        rows.append([*cell, *(first[f"break_even_{n}"] for n in names)])
    text += table(head, rows)
    text += ["", "software_handoff_cycles is left out: under the new charge every mode pays it."]
    if cohmeleon:
        text += ["", "## Cohmeleon form: each mode over software_uncached", "",
                 "Per workload and seed, the mode's modeled cycles (new charge, base coefficients, "
                 "maintenance included) and memory line reads + writes over software_uncached's on the "
                 "same trace; the median over seeds, then the geometric mean over workloads. "
                 "Lower is fewer cycles or "
                 "accesses than software_uncached.", ""]
        def median(values):
            values = [v for v in values if v is not None]
            return statistics.median(values) if values else None
        # Seeds collapse to their median first, so each workload counts once in the mean.
        grouped_c = {}
        for row in cohmeleon:
            key = (row["experiment"], row["mode"], row["read_grant"], row["budget"], row["region_lines"])
            grouped_c.setdefault(key, {}).setdefault(row["workload"], []).append(row)
        ratios = ("cycles_ratio_serial", "cycles_ratio_critical", "memory_ratio")
        head = ["experiment", "mode", "grant", "budget", "R", "workloads", "cycles serial", "cycles critical",
                "memory accesses"]
        rows = [[*key, len(by_workload),
                 *(number(geometric_mean([median(r[c] for r in seeds) for seeds in by_workload.values()]))
                   for c in ratios)]
                for key, by_workload in sorted(grouped_c.items())]
        text += table(head, rows)
        for experiment in sorted({r["experiment"] for r in cohmeleon}):
            rows_e = [r for r in cohmeleon if r["experiment"] == experiment]
            modes = sorted({r["mode"] for r in rows_e})
            per = {}
            # Software rows have no budget: each budget's line repeats them.
            settings = sorted({(r["read_grant"], r["budget"], r["region_lines"]) for r in rows_e
                               if r["mode"] not in le.SOFTWARE_MODES}) or [("", "", "")]
            for r in rows_e:
                for setting in (settings if r["mode"] in le.SOFTWARE_MODES
                                else [(r["read_grant"], r["budget"], r["region_lines"])]):
                    per.setdefault((r["workload"], *setting), {}).setdefault(r["mode"], []).append(r)
            text += ["", f"### {experiment} per workload (serial cycles, memory accesses), seed median", ""]
            rows = [[*key, *("" if mode not in by_mode else
                             f"{number(median(r['cycles_ratio_serial'] for r in by_mode[mode]))}, "
                             f"{number(median(r['memory_ratio'] for r in by_mode[mode]))}" for mode in modes)]
                    for key, by_mode in sorted(per.items())]
            text += table(["workload", "grant", "budget", "R", *modes], rows)
    return "\n".join(text) + "\n"


def write_csv(path, rows):
    buffer = io.StringIO()
    columns = list(dict.fromkeys(c for row in rows for c in row))
    writer = csv.DictWriter(buffer, columns, lineterminator="\n")
    writer.writeheader()
    writer.writerows({k: "" if v is None else f"{v:.6g}" if isinstance(v, float) else v
                      for k, v in row.items()} for row in rows)
    Path(path).write_text(buffer.getvalue(), encoding="utf-8")


def load_handoff_lines(path):
    """{trace_sha256: lines its HANDOFFs cover} from a CSV with those two columns."""
    with open(path, newline="", encoding="utf-8") as handle:
        return {row["trace_sha256"]: int(row["handoff_lines_covered"]) for row in csv.DictReader(handle)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--coefficients", default=str(le.COEFFICIENTS_FILE))
    parser.add_argument("--handoff-lines", help="CSV of trace_sha256, handoff_lines_covered: prices c_scan")
    parser.add_argument("--scan-cycles", type=float, default=1, help="c_scan per line covered (default 1)")
    parser.add_argument("--csv", help="write one row per cell and seed here")
    parser.add_argument("--cohmeleon-csv", help="write the Cohmeleon-form rows here")
    parser.add_argument("--out", help="write the Markdown report here instead of stdout")
    parser.add_argument("raw_csv", nargs="+")
    args = parser.parse_args(argv)
    try:
        coefficients = le.load_coefficients(args.coefficients)
        for changes in PUBLISHED_POINTS.values():
            for name, value in changes.items():
                if value not in coefficients[name]["sweep"]:
                    raise ValueError(f"{args.coefficients}: {name} sweep lacks the published point {value}")
        link_points = le.load_link_cost(args.coefficients)["link_factor"]["points"]
        if args.handoff_lines:
            covered = load_handoff_lines(args.handoff_lines)
            scan_note = f"Scan priced: c_scan {args.scan_cycles:g} per line covered ({args.handoff_lines})."

            def scan(row):
                if row["mode"] not in le.SOFTWARE_MODES:
                    return 0, 0
                if row["trace_sha256"] not in covered:
                    raise ValueError(f"{args.handoff_lines}: no lines covered for trace {row['trace_sha256']}")
                return covered[row["trace_sha256"]], args.scan_cycles
        else:
            scan_note = ("Scan not priced: raw.csv has no lines covered per HANDOFF, so the new charge's "
                         "c_scan is 0 here and any c_scan > 0 lowers a positive k*.")

            def scan(row):
                return 0, 0
        experiments = index_rows(args.raw_csv)
        records = [seed_record(cell, seed, sw, hw, coefficients, link_points, scan)
                   for cell, seed, sw, hw in cells(experiments)]
        cohmeleon = cohmeleon_rows(experiments, coefficients, scan)
    except (OSError, ValueError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    if args.csv:
        write_csv(args.csv, records)
    if args.cohmeleon_csv:
        write_csv(args.cohmeleon_csv, cohmeleon)
    text = markdown(records, cohmeleon, coefficients, scan_note, args.raw_csv)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
