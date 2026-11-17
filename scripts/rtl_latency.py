#!/usr/bin/env python3
"""RTL latency across modes: replay an experiment's synthetic presets through
the line, region and dual RTL at equal storage, and tabulate the measured
latency_cycles (docs/metrics.md) per workload, mode and operation type.

The experiment file is the one make compare reads (default
configs/experiments/mode-compare-tiny.yml). Its configurations come from
compare_modes.expand, so each mode gets the same capacities as in the model
comparison: the largest whole-set tables within line mode's tracking bits.
Modes outside the RTL subset (software, the owner bypass, sectored and the
MGD variants) are skipped and named. Each (workload, experiment seed) trace is
generated once with make workload-gen into <out>/traces/.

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
RTL_MODES = compare_modes.MODES  # line, region, dual: the modes the RTL runs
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


def rtl_runs(experiment: dict, base: dict) -> tuple[list[dict], list[str]]:
    """The experiment's runs the RTL can replay, and the modes it skips."""
    runs = compare_modes.expand(experiment, base)
    skipped = sorted({run["mode"] for run in runs if run["mode"] not in RTL_MODES})
    return [run for run in runs if run["mode"] in RTL_MODES], skipped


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


def plan(runs: list[dict], experiment_path: str, base_config: str, sim_seeds, out: Path):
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
            name = (f"{run['workload']}/s{run['seed']}/{run['budget']}-{run['read_grant']}/{run['mode']}"
                    f"/seed{sim_seed}")
            planned.append((record, rtl_test.Case(name, "line_trace", "synthetic", sim_seed, str(config),
                                                  str(trace_dir / "trace"), str(trace_dir / "manifest.json"))))
    return planned


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--experiment", default="configs/experiments/mode-compare-tiny.yml",
                        help="experiment file, as for make compare")
    parser.add_argument("--seeds", type=rtl_test.parse_seeds, default={1, 2, 3},
                        help="memory-timing seeds, such as 1 or 1,2,3 (default 1,2,3)")
    parser.add_argument("--case-jobs", type=rtl_test.parse_case_jobs, default=rtl_test.CASE_JOBS,
                        help=f"most simulations at once, 1 to {rtl_test.MAX_JOBS} (default {rtl_test.CASE_JOBS})")
    parser.add_argument("--out", type=Path, default=ROOT / "runs" / "rtl-latency", help="output directory")
    args = parser.parse_args()
    out = args.out.resolve()
    try:
        rtl_test.check_replaceable(out)
        experiment = yaml.safe_load((ROOT / args.experiment).read_text(encoding="utf-8"))
        base = compare_modes.read_flat_config(ROOT / experiment["base_config"])
        runs, skipped = rtl_runs(experiment, base)
    except (ValueError, OSError, KeyError) as error:
        print(f"rtl-latency: {error}", file=sys.stderr)
        return 2
    modes = [mode for mode in RTL_MODES if any(run["mode"] == mode for run in runs)]
    if not runs:
        print("rtl-latency: the experiment has no line, region or dual runs", file=sys.stderr)
        return 2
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
            print(f"rtl-latency: skipping modes outside the RTL subset: {', '.join(skipped)}", flush=True)
        planned = plan(runs, args.experiment, experiment["base_config"], args.seeds, out)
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
    (out / "summary.json").write_text(json.dumps({
        "schema_version": 1, "backend": "rtl", "experiment": args.experiment,
        "note": "synthetic workloads; latency in this project's RTL cycles, not a real system's",
        "skipped_modes": skipped, "cases": records}, indent=2) + "\n")
    rows = latency_table(records, modes)
    write_csv(rows, out / "latency.csv")
    table = markdown_table(rows, modes)
    (out / "latency.md").write_text(
        f"RTL latency_cycles (issue to completion) from {args.experiment}, pooled over memory-timing seeds "
        f"{','.join(map(str, sorted(args.seeds)))}. Synthetic workloads; this project's RTL cycles.\n\n" + table)
    print(table, end="")
    print(f"rtl-latency: {len(cases) - failures} of {len(cases)} cases passed; table {out / 'latency.md'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
