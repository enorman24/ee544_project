#!/usr/bin/env python3
"""RTL latency across modes: replay an experiment's synthetic presets through
the RTL in every compared mode it runs, at equal storage, and tabulate the
measured latency_cycles (docs/metrics.md) per workload, mode and operation type.

The experiment file is the one make compare reads (default
configs/experiments/rtl-latency-tiny.yml). Its configurations come from
compare_modes.expand, so each mode gets the same capacities as in the model
comparison: the largest whole-set tables within line mode's tracking bits.
Modes outside RTL_MODES (software, broadcast, and any option the RTL rejects) are
skipped and named. --tables sram runs the SRAM-table build (decision 0003
section 11) instead, skipping also the modes it rejects, into
runs/rtl-latency-sram/ by default, with its simulation-only counts per mode. Each (workload, experiment seed) trace is generated once
with make workload-gen into <out>/traces/. --dry-run lists the modes and
cases and runs nothing.

Cases run in rtl_test.py's pool, under its locks and CPU pinning: every simv
built first (build/vcs-nodebug/, shared with make rtl-test), then at most
--case-jobs simulations at once, never more than 8 jobs. Each memory-timing
seed is one run; the table pools count, sum and max over seeds. Only groups in
which every mode passed count, so every mode in a row replays the same records.

Outputs in <out>: cases/<case>/ (sim.log, result.json), configs/, traces/,
run.log, summary.json (every case and its outcome), latency.csv and
latency.md. RTL cycles are this project's RTL timing (a testbench memory with
seeded stalls), not a real system's; the workloads are synthetic.

Run through Make: `make rtl-latency`.
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

import yaml

import compare_modes
import rtl_test

ROOT = rtl_test.ROOT
# The compared modes the RTL runs (model/src/config.cc validate_rtl_subset and
# dgc_cfg_sv reject the rest), in table order. A mode whose RTL lands is one more name.
RTL_MODES = ("line", "region", "region_sectored", "region_buffer", "region_buffer_charged", "dual",
             "dual_merge", "dual_pool", "dual_pool_merge", "dual_bypass", "dual_bypass_charged",
             "dual_bypass_resync", "dual_bypass_resync_charged", "dual_bypass_split", "dual_bypass_split_charged",
             "dual_bypass_resync_split", "dual_bypass_resync_split_charged", "line_hidden", "dual_hidden")
OPERATIONS = ("read", "write", "handoff")
ALL_WORKLOADS = "all"
# A record's key without the mode: the runs of one group replay the same records.
GROUP_KEYS = ("workload", "experiment_seed", "budget", "read_grant", "simulation_seed")


def config_name(run: dict) -> str:
    """One file per distinct configuration, so workloads share a simv build."""
    return f"s{run['seed']}-{run['budget']}-{run['read_grant']}-{run['mode']}"


def config_text(run: dict, experiment: str) -> str:
    lines = [f"# {config_name(run)}: expanded by scripts/rtl_latency.py from {experiment}; "
             f"budget {run['budget']} = {run['budget_bits']} tracking bits (line mode)."]
    lines += [f"{name}: {run['config'][name]}" for name in compare_modes.CONFIG_FIELDS]
    return "\n".join(lines) + "\n"


def rtl_runs(experiment: dict, base: dict, tables: str = "flops") -> tuple[list[dict], list[str]]:
    """The experiment's runs the RTL can replay, and the modes it skips: with
    SRAM tables also those whose configuration g_sram_check rejects."""
    def replayed(run):
        return run["mode"] in RTL_MODES and not (
            tables == "sram" and rtl_test.sram_rejection({k: str(v) for k, v in run["config"].items()}))
    runs = compare_modes.expand(experiment, base)
    skipped = sorted({run["mode"] for run in runs if not replayed(run)})
    return [run for run in runs if replayed(run)], skipped


def generate_trace(workload: str, seed: int, base_config: str, root: Path) -> Path:
    """make workload-gen into root; return the trace directory it printed."""
    out = subprocess.run(
        ["make", "-s", "--no-print-directory", "workload-gen", f"WORKLOAD_PRESET={workload}",
         f"WORKLOAD_CONFIG={base_config}", f"WORKLOAD_SEED={seed}", f"WORKLOAD_ROOT={root}"],
        cwd=ROOT, check=True, capture_output=True, text=True)
    return Path(out.stdout.strip().splitlines()[-1])


def complete_groups(records: list[dict]) -> list[dict]:
    """The records of every group in which each run passed."""
    failed = {tuple(r[k] for k in GROUP_KEYS) for r in records if r["status"] != "PASS"}
    return [r for r in records if tuple(r[k] for k in GROUP_KEYS) not in failed]


def latency_table(records: list[dict], modes) -> list[dict]:
    """Pool latency_cycles over seeds, per (workload, budget, read grant,
    operation), with one {count, sum, mean, max} per mode, then the same over
    all workloads. Records of groups with a failed run are left out. Raises if
    the modes of a row did not replay the same number of operations."""
    pooled = {}
    for record in complete_groups(records):
        for workload in (record["workload"], ALL_WORKLOADS):
            for operation, cycles in record["latency_cycles"].items():
                key = (workload, record["budget"], record["read_grant"], operation)
                cell = pooled.setdefault(key, {}).setdefault(record["mode"], {"count": 0, "sum": 0, "max": 0})
                cell["count"] += cycles["count"]
                cell["sum"] += cycles["sum"]
                cell["max"] = max(cell["max"], cycles["max"])
    workloads = list(dict.fromkeys(r["workload"] for r in records)) + [ALL_WORKLOADS]
    budgets = list(dict.fromkeys(r["budget"] for r in records))
    grants = list(dict.fromkeys(r["read_grant"] for r in records))
    rows = []
    for workload in workloads:
        for budget in budgets:
            for grant in grants:
                for operation in OPERATIONS:
                    cells = pooled.get((workload, budget, grant, operation))
                    if not cells:
                        continue
                    counts = {mode: cells[mode]["count"] for mode in modes if mode in cells}
                    if len(set(counts.values())) != 1 or len(counts) != len(modes):
                        raise ValueError(f"{workload} {budget} {grant} {operation}: operation counts "
                                         f"differ between modes: {counts}")
                    for cell in cells.values():
                        cell["mean"] = cell["sum"] / cell["count"]
                    rows.append({"workload": workload, "budget": budget, "read_grant": grant,
                                 "operation": operation, "count": counts[modes[0]],
                                 "modes": {mode: cells[mode] for mode in modes}})
    return rows


def markdown_table(rows: list[dict], modes) -> str:
    header = ["workload", "budget", "read grant", "operation", "count"]
    for mode in modes:
        header += [f"{mode} mean", f"{mode} max"]
    lines = ["| " + " | ".join(header) + " |", "|" + " --- |" * len(header)]
    for row in rows:
        cells = [row["workload"], row["budget"], row["read_grant"], row["operation"], str(row["count"])]
        for mode in modes:
            cells += [f"{row['modes'][mode]['mean']:.1f}", str(row["modes"][mode]["max"])]
        lines.append("| " + " | ".join(cells) + " |")
    return "\n".join(lines) + "\n"


def write_csv(rows: list[dict], path: Path) -> None:
    with open(path, "w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["workload", "budget", "read_grant", "operation", "mode", "count", "sum", "mean", "max"])
        for row in rows:
            for mode, cell in row["modes"].items():
                writer.writerow([row["workload"], row["budget"], row["read_grant"], row["operation"], mode,
                                 cell["count"], cell["sum"], f"{cell['mean']:.3f}", cell["max"]])


def case_name(run: dict, sim_seed: int) -> str:
    return f"{run['workload']}/s{run['seed']}/{run['budget']}-{run['read_grant']}/{run['mode']}/seed{sim_seed}"


def dry_run_text(runs: list[dict], skipped: list[str], modes: list[str], sim_seeds) -> str:
    """What a run would do: its modes, each mode's capacities, and every case."""
    lines = [f"modes: {', '.join(modes)}", f"skipped modes: {', '.join(skipped) or 'none'}"]
    shown = set()
    for run in runs:
        key = (run["budget"], run["mode"])
        if key not in shown:
            shown.add(key)
            config = run["config"]
            lines.append(f"  {run['budget']} {run['mode']}: {config_name(run)}, {config['mode']} mode, "
                         f"line {config['directory_line_entries']}/{config['directory_line_ways']}, "
                         f"region {config['directory_region_entries']}/{config['directory_region_ways']}, "
                         f"region_entry {config['region_entry']}, dual_merge {config['dual_merge']}, "
                         f"pool {config['dual_pool_entries']}/{config['dual_pool_ways']}, "
                         f"owner bypass {config['owner_bypass_entries']}/{config['owner_bypass_ways']}")
    names = [case_name(run, seed) for run in runs for seed in sorted(sim_seeds)]
    return "\n".join(lines + [f"cases ({len(names)}):"] + names) + "\n"


def plan(runs: list[dict], experiment_path: str, base_config: str, sim_seeds, out: Path,
         tables: str = "flops"):
    """Write the configs and traces; return (record without its outcome, Case) pairs."""
    (out / "configs").mkdir()
    traces = {}
    planned = []
    for run in runs:
        config = out / "configs" / f"{config_name(run)}.yml"
        if not config.exists():
            config.write_text(config_text(run, experiment_path))
        trace_key = (run["workload"], run["seed"])
        if trace_key not in traces:
            traces[trace_key] = generate_trace(run["workload"], run["seed"], base_config, out / "traces")
        trace_dir = traces[trace_key]
        for sim_seed in sorted(sim_seeds):
            record = {"workload": run["workload"], "experiment_seed": run["seed"], "budget": run["budget"],
                      "budget_bits": run["budget_bits"], "read_grant": run["read_grant"], "mode": run["mode"],
                      "simulation_seed": sim_seed, "config": str(config), "trace": str(trace_dir / "trace")}
            name = ("sram/" if tables == "sram" else "") + case_name(run, sim_seed)
            planned.append((record, rtl_test.Case(name, "line_trace", "synthetic", sim_seed,
                                                  str(config), str(trace_dir / "trace"),
                                                  str(trace_dir / "manifest.json"), tables=tables)))
    return planned


def sram_counts(case_out: Path) -> dict[str, int]:
    """line_trace_tb's SRAM counts from a case's sim.log (rtl_test.SRAM_COUNTS)."""
    log = case_out / "sim.log"
    match = rtl_test.SRAM_COUNTS_LINE.search(log.read_text(errors="replace")) if log.exists() else None
    return dict(zip(rtl_test.SRAM_COUNTS, map(int, match.groups()))) if match else {}


def sram_counts_table(records: list[dict], modes) -> str:
    """The SRAM counts summed per mode over the passing runs."""
    header = ["mode"] + list(rtl_test.SRAM_COUNTS)
    lines = ["| " + " | ".join(header) + " |", "|" + " --- |" * len(header)]
    for mode in modes:
        sums = [sum(r["sram_counts"].get(name, 0) for r in records if r["mode"] == mode and r["status"] == "PASS")
                for name in rtl_test.SRAM_COUNTS]
        lines.append("| " + " | ".join([mode] + [str(value) for value in sums]) + " |")
    return "\n".join(lines) + "\n"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--experiment", default="configs/experiments/rtl-latency-tiny.yml",
                        help="experiment file, as for make compare")
    parser.add_argument("--seeds", type=rtl_test.parse_seeds, default={1, 2, 3},
                        help="memory-timing seeds, such as 1 or 1,2,3 (default 1,2,3)")
    parser.add_argument("--case-jobs", type=rtl_test.parse_case_jobs, default=rtl_test.CASE_JOBS,
                        help=f"most simulations at once, 1 to {rtl_test.MAX_JOBS} (default {rtl_test.CASE_JOBS})")
    parser.add_argument("--out", type=Path,
                        help="output directory (default runs/rtl-latency, or runs/rtl-latency-sram with "
                        "--tables sram)")
    parser.add_argument("--tables", choices=("flops", "sram"), default="flops",
                        help="the directory's tables: flops (default) or sram, which skips the modes whose "
                        "configuration the SRAM build rejects")
    parser.add_argument("--dry-run", action="store_true",
                        help="list the modes and cases, then stop: no VCS, no traces, no output directory")
    args = parser.parse_args(argv)
    sram = args.tables == "sram"
    out = (args.out or ROOT / "runs" / ("rtl-latency-sram" if sram else "rtl-latency")).resolve()
    try:
        if not args.dry_run:
            rtl_test.check_replaceable(out)
        experiment = yaml.safe_load((ROOT / args.experiment).read_text(encoding="utf-8"))
        base = compare_modes.read_flat_config(ROOT / experiment["base_config"])
        runs, skipped = rtl_runs(experiment, base, args.tables)
    except (ValueError, OSError, KeyError) as error:
        print(f"rtl-latency: {error}", file=sys.stderr)
        return 2
    modes = [mode for mode in RTL_MODES if any(run["mode"] == mode for run in runs)]
    if not runs:
        print(f"rtl-latency: the experiment has no runs in an RTL mode ({', '.join(RTL_MODES)})",
              file=sys.stderr)
        return 2
    if args.dry_run:
        print(dry_run_text(runs, skipped, modes, args.seeds), end="")
        return 0
    for name in ("VCS_HOME", "SNPSLMD_LICENSE_FILE"):
        if not os.environ.get(name):
            print(f"rtl-latency: {name} is not set; run through make rtl-latency", file=sys.stderr)
            return 2
    try:
        locks = rtl_test.take_locks(rtl_test.LOCKS)
    except rtl_test.LockHeld as held:
        print(f"rtl-latency: {held.args[0]} is held: a regression or make sim is running; not running",
              file=sys.stderr)
        return 2
    cpus = rtl_test.pin_process()
    if cpus is None:
        print(f"rtl-latency: could not pin to {rtl_test.MAX_JOBS} CPUs; not running", file=sys.stderr)
        return 2
    jobs = min(rtl_test.MAX_JOBS, len(cpus))
    case_jobs = min(args.case_jobs, jobs)
    rtl_test.catch_signals(rtl_test.stop_on_signal, (signal.SIGTERM, signal.SIGHUP))

    try:
        shutil.rmtree(out, ignore_errors=True)
        out.mkdir(parents=True)
        (out / rtl_test.MARKER).write_text("Written by scripts/rtl_latency.py, which clears this directory "
                                           "on its next run.\n")
        if skipped:
            print(f"rtl-latency: skipping modes outside the RTL subset"
                  f"{' or rejected by the SRAM build' if sram else ''}: {', '.join(skipped)}", flush=True)
        if sram:
            print(f"rtl-latency: SRAM tables, behavioral memory; modes run: {', '.join(modes)}", flush=True)
        planned = plan(runs, args.experiment, experiment["base_config"], args.seeds, out, args.tables)
        cases = [case for _, case in planned]
        print(f"rtl-latency: {len(cases)} cases, up to {jobs} jobs ({case_jobs} simulations) on CPUs "
              f"{sorted(cpus)}; log {out / 'run.log'}", flush=True)
        start = time.monotonic()
        with open(out / "run.log", "w") as run_log:
            failures = rtl_test.run_cases(cases, out / "cases", jobs, case_jobs, run_log,
                                          [lock.fileno() for lock in locks])
            run_log.write(f"finished in {time.monotonic() - start:.1f} s\n")
    except KeyboardInterrupt:
        print("rtl-latency: interrupted; every job stopped", file=sys.stderr)
        return 130
    except rtl_test.Stopped as stop:
        print(f"rtl-latency: stopped by signal {stop.args[0]}; every job stopped", file=sys.stderr)
        return 128 + stop.args[0]
    except (subprocess.CalledProcessError, OSError) as error:
        print(f"rtl-latency: stopped by an error: {error}", file=sys.stderr)
        return 1

    records = [dict(record, status=case.result["_status"], error=case.result.get("_error"),
                    latency_cycles=case.result.get("rtl", {}).get("latency_cycles", {}))
               for record, case in planned]
    if sram:
        for record, (_, case) in zip(records, planned):
            record["sram_counts"] = sram_counts(out / "cases" / case.name)
    (out / "summary.json").write_text(json.dumps({
        "schema_version": 1, "backend": "rtl", "experiment": args.experiment, "tables": args.tables,
        "note": "synthetic workloads; latency in this project's RTL cycles, not a real system's",
        "skipped_modes": skipped, "cases": records}, indent=2) + "\n")
    rows = latency_table(records, modes)
    write_csv(rows, out / "latency.csv")
    table = markdown_table(rows, modes)
    label = ""
    if sram:
        label = (f"SRAM tables, behavioral memory (decision 0003 section 11). Modes run: {', '.join(modes)}; "
                 f"skipped: {', '.join(skipped) or 'none'}. ")
        table += ("\nSimulation-only SRAM counts per mode, summed over the passing runs:\n\n"
                  + sram_counts_table(records, modes))
    (out / "latency.md").write_text(
        f"RTL latency_cycles (issue to completion) from {args.experiment}, pooled over memory-timing seeds "
        f"{','.join(map(str, sorted(args.seeds)))}. {label}Synthetic workloads; this project's RTL "
        "cycles.\n\n" + table)
    print(table, end="")
    print(f"rtl-latency: {len(cases) - failures} of {len(cases)} cases passed; table {out / 'latency.md'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
