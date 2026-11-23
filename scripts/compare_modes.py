#!/usr/bin/env python3
"""Compare line, region, and dual modes on synthetic workloads (model only).

usage: compare_modes.py --experiment FILE.yml --binary RUNNER --build-info INFO.json
                        [--jobs N] [--work-root DIR] [--results-root DIR]

The experiment file (full YAML, read only here; see configs/experiments/) is
expanded into one flat run configuration per workload, seed, budget, read grant,
and mode. Each (workload, seed) trace is generated once and replayed in every
configuration through scripts/run_model.py. Runs that fail keep their
failure.json under the work directory and stay out of every table.

Capacities follow docs/metrics.md (tracking_bits) and the plan decisions 2-3:
the budget B is the tracking_bits of line mode at L = factor * cpu_cache_lines.
Region mode gets the largest whole number of sets within B. Dual mode gets the
largest whole number of sets for each table within B/2. A base table whose ways
equal its entries stays fully associative (one set, ways = entries); any other
table keeps its ways. Inactive capacity fields keep the base value. The base
config must have two agents with one cache size, which the factor assumes.

Outputs: <work-root>/<name>/ holds traces, configurations, and every run's saved
inputs; <results-root>/<name>/ holds raw.csv (counters and run details per run),
summary.csv, summary.md, run-details.json, and a copy of the experiment file.
"""

import argparse
import concurrent.futures
import csv
import datetime
import hashlib
import json
from pathlib import Path
import platform
import shlex
import shutil
import statistics
import subprocess
import sys
import time

import yaml

import rtl_test

ROOT = Path(__file__).resolve().parents[1]
GENERATE = ROOT / "workloads/generators/generate.py"
PRESETS = ROOT / "workloads/generators/presets"
RUN_MODEL = ROOT / "scripts/run_model.py"

ADDRESS_BITS = 32
AGENTS = 2  # the budget factor assumes two agents with one cache size
CONFIG_FIELDS = ("mode", "memory_bytes", "line_bytes", "region_lines", "agent_count", "cpu_agents",
                 "cpu_cache_lines", "accel_cache_lines", "cache_ways", "directory_line_entries",
                 "directory_line_ways", "directory_region_entries", "directory_region_ways",
                 "replacement", "read_grant", "dirty_transfer", "upgrade_grant", "clean_eviction",
                 "seed")
EXPERIMENT_KEYS = {"base_config", "workloads", "seeds", "modes", "read_grants", "budgets",
                   "full_check_every"}
MODES = ("line", "region", "dual")
READ_GRANTS = ("shared", "exclusive")
CAUSES = ("coherence", "cache_replacement", "directory_replacement", "split_replacement")

# Derived numbers per 1,000 READ and WRITE records (plan decision 11). A name
# ending in .total sums the counter's causes (or both tables' evictions).
PER_1K = (
    "directory_demand_lookups",
    *(f"invalidated_lines.{c}" for c in CAUSES), "invalidated_lines.total",
    "false_invalidated_lines", "collateral_downgraded_lines", "downgraded_lines",
    *(f"dirty_writeback_lines.{c}" for c in CAUSES), "dirty_writeback_lines.total",
    "memory_line_reads", "memory_line_writes", "cache_permission_misses",
    "line_directory_evictions", "region_directory_evictions", "directory_evictions.total",
    "split_line_allocations", "split_owner_transfers",
)
PEAKS = ("peak_line_over_capacity", "peak_region_over_capacity")
# Headline columns of summary.md: (heading, per-1,000 metric)
HEADLINE = (
    ("demand lookups", "directory_demand_lookups"), ("invalidated", "invalidated_lines.total"),
    ("false inval.", "false_invalidated_lines"), ("downgrades", "downgraded_lines"),
    ("dirty writebacks", "dirty_writeback_lines.total"), ("mem reads", "memory_line_reads"),
    ("mem writes", "memory_line_writes"), ("dir. evictions", "directory_evictions.total"),
)
CXL_HEADLINE = (
    ("remote requests", "cxl_traffic.requests"),
    ("remote snoops", "cxl_traffic.snoops"),
    ("replacement snoops", "cxl_traffic.replacement_snoops"),
    ("host → device bytes", "cxl_traffic.host_to_device_payload_bytes"),
    ("device → host bytes", "cxl_traffic.device_to_host_payload_bytes"),
)
TRACE_STAT_HEADLINE = (
    "lines_touched", "lines_touched_by_both", "regions_touched", "regions_touched_by_both",
    "regions_touched_by_both_without_shared_line", "mean_lines_per_region", "max_lines_per_region",
)


# -- storage budget (docs/metrics.md, Configured metadata storage) ------------

def pointer_bits(n):
    """p(n) = ceil(log2(n)), with p(1) = 0."""
    return (n - 1).bit_length()


def log2_exact(n):
    return n.bit_length() - 1


def unit_tag_bits(config, kind):
    """T_L or T_R: address bits above the line or region offset."""
    unit_bytes = config["line_bytes"] * (config["region_lines"] if kind == "region" else 1)
    return ADDRESS_BITS - log2_exact(unit_bytes)


def other_bits(config, kind):
    """Bits of one entry besides its tag: valid, then state and permissions or owner and presence."""
    agents = config["agent_count"]
    if kind == "dual_region":
        return 1 + pointer_bits(agents) + config["region_lines"]
    return 1 + 2 + agents


def stored_tag_bits(unit_tag, sets):
    """T' = T - floor(log2 S): the set index supplies the low bits of the unit number."""
    tag = unit_tag - log2_exact(sets)
    if tag < 0:
        raise ValueError(f"{sets} sets leave no tag bits of a {unit_tag}-bit unit number")
    return tag


def directory_tables(config):
    """The active directory tables of a flat configuration, with their storage layout."""
    mode = config["mode"]
    kinds = {"line": (("line", "line"),), "region": (("region", "region"),),
             "dual": (("line", "line"), ("region", "dual_region"))}
    if mode not in kinds:
        raise ValueError(f"no tracking_bits formula for mode {mode}")
    tables = []
    for table, kind in kinds[mode]:
        entries, ways = config[f"directory_{table}_entries"], config[f"directory_{table}_ways"]
        if ways < 1 or entries % ways:
            raise ValueError(f"directory_{table}_entries {entries} is not a multiple of ways {ways}")
        sets = entries // ways
        unit = unit_tag_bits(config, table)
        tables.append({"name": table, "entries": entries, "ways": ways, "sets": sets,
                       "tag_bits": stored_tag_bits(unit, sets),
                       "other_bits": other_bits(config, kind)})
    return tables


def tracking_bits(config):
    """Provisioned tracking bits of the active tables: entries times entry bits, nothing else.

    Software mode has no directory, so it has none.
    """
    if config["mode"] == "software":
        return 0
    return sum(t["entries"] * (t["tag_bits"] + t["other_bits"]) for t in directory_tables(config))


def largest_table(unit_tag, other, ways, budget):
    """Return (entries, ways) of the largest table whose bits fit in `budget`.

    ways None means fully associative: one set, so the full tag, and any entry count.
    Otherwise the table has the given ways and the most whole sets that fit. Cost is not
    monotonic in sets (the tag shrinks by a bit at each power of two), so the search
    runs down from the largest conceivable count rather than bisecting.
    """
    if ways is None:
        entries = budget // (unit_tag + other)
        if entries < 1:
            raise ValueError(f"budget {budget} bits is too small for one entry")
        return entries, entries
    for sets in range(budget // (ways * other), 0, -1):
        if unit_tag - log2_exact(sets) >= 0 and sets * ways * (
                other + unit_tag - log2_exact(sets)) <= budget:
            return sets * ways, ways
    raise ValueError(f"budget {budget} bits is too small for one set of {ways} entries")


def budget_capacities(base, mode, line_entries):
    """Return (budget bits, config) for `mode` within line mode's tracking_bits at L = line_entries.

    Selection rules (fully associative tables, whole sets): docs/metrics.md, storage budgets.
    """
    if mode not in MODES:
        raise ValueError(f"mode {mode} is not compared")
    ways = {t: None if base[f"directory_{t}_ways"] == base[f"directory_{t}_entries"]
            else base[f"directory_{t}_ways"] for t in ("line", "region")}
    if ways["line"] is not None and line_entries % ways["line"]:
        raise ValueError(f"{line_entries} line entries is not a multiple of {ways['line']} ways")
    line_sets = 1 if ways["line"] is None else line_entries // ways["line"]
    budget = line_entries * (other_bits(base, "line") + stored_tag_bits(
        unit_tag_bits(base, "line"), line_sets))
    config = dict(base, mode=mode)
    if mode == "line":
        config["directory_line_entries"] = line_entries
        config["directory_line_ways"] = ways["line"] or line_entries
    else:
        # Dual mode gives each table half of the budget.
        tables = ((("region", "region", budget),) if mode == "region" else
                  (("line", "line", budget // 2), ("region", "dual_region", budget // 2)))
        for table, kind, share in tables:
            entries, table_ways = largest_table(
                unit_tag_bits(base, table), other_bits(base, kind), ways[table], share)
            config[f"directory_{table}_entries"] = entries
            config[f"directory_{table}_ways"] = table_ways
    return budget, config


# -- experiment expansion ----------------------------------------------------

def read_flat_config(path):
    config = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    if not isinstance(config, dict) or set(config) != set(CONFIG_FIELDS):
        raise ValueError(f"{path}: expected exactly the fields {CONFIG_FIELDS}")
    if config["agent_count"] != AGENTS or config["cpu_cache_lines"] != config["accel_cache_lines"]:
        raise ValueError(f"{path}: expected {AGENTS} agents and equal cache sizes")
    return config


def load_experiment(path):
    experiment = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    if not isinstance(experiment, dict) or set(experiment) - {"cxl_traffic"} != EXPERIMENT_KEYS:
        raise ValueError(f"{path}: expected {sorted(EXPERIMENT_KEYS)} and optional cxl_traffic")
    if type(experiment.get("cxl_traffic", False)) is not bool:
        raise ValueError(f"{path}: cxl_traffic must be a boolean")

    def integers(key):
        values = experiment[key]
        if not isinstance(values, list) or not values or not all(
                type(v) is int and v >= 0 for v in values):
            raise ValueError(f"{path}: {key} must be a nonempty list of nonnegative integers")

    def choices(key, allowed):
        values = experiment[key]
        if not isinstance(values, list) or not values or any(v not in allowed for v in values):
            raise ValueError(f"{path}: {key} must be a nonempty list from {allowed}")

    integers("seeds")
    choices("modes", MODES)
    if experiment.get("cxl_traffic") and "region" in experiment["modes"]:
        raise ValueError(f"{path}: cxl_traffic supports line and dual modes")
    choices("read_grants", READ_GRANTS)
    workloads = experiment["workloads"]
    if not isinstance(workloads, list) or not workloads or not all(
            isinstance(w, str) and (PRESETS / f"{w}.yml").is_file() for w in workloads):
        raise ValueError(f"{path}: workloads must be preset names under {PRESETS}")
    budgets = experiment["budgets"]
    if not isinstance(budgets, dict) or not budgets or not all(
            isinstance(k, str) and type(v) is int and v > 0 for k, v in budgets.items()):
        raise ValueError(f"{path}: budgets must map labels to positive integer factors")
    if type(experiment["full_check_every"]) is not int or experiment["full_check_every"] < 1:
        raise ValueError(f"{path}: full_check_every must be a positive integer")
    return experiment


def expand(experiment, base):
    """One entry per run, in the order workload, seed, budget, read grant, mode."""
    runs = []
    for workload in experiment["workloads"]:
        for seed in experiment["seeds"]:
            for label, factor in experiment["budgets"].items():
                for grant in experiment["read_grants"]:
                    for mode in experiment["modes"]:
                        budget, config = budget_capacities(
                            base, mode, factor * base["cpu_cache_lines"])
                        config.update(read_grant=grant, seed=seed)
                        runs.append({
                            "run_id": f"{workload}.s{seed}.{label}.{grant}.{mode}",
                            "workload": workload, "seed": seed, "mode": mode,
                            "read_grant": grant, "budget": label, "budget_bits": budget,
                            "config": {field: config[field] for field in CONFIG_FIELDS},
                        })
    return runs


def flat_config_text(run):
    lines = [f"# {run['run_id']}: expanded by scripts/compare_modes.py; budget {run['budget']} "
             f"= {run['budget_bits']} tracking bits (line mode)."]
    lines += [f"{field}: {run['config'][field]}" for field in CONFIG_FIELDS]
    return "\n".join(lines) + "\n"


# -- running -----------------------------------------------------------------

def generate_trace(workload, seed, base_config_path, work):
    out = subprocess.run(
        [sys.executable, str(GENERATE), "--preset", str(PRESETS / f"{workload}.yml"),
         "--config", str(base_config_path), "--seed", str(seed), "--out-root", str(work / "traces")],
        capture_output=True, text=True)
    if out.returncode != 0:
        raise RuntimeError(f"generating {workload} seed {seed} failed: {out.stderr.strip()}")
    trace_dir = Path(out.stdout.strip())
    return {"trace": trace_dir / "trace",
            "manifest_path": trace_dir / "manifest.json",
            "manifest": json.loads((trace_dir / "manifest.json").read_text(encoding="utf-8"))}


def run_one(run, trace, args, full_check_every, work, cxl_traffic=False):
    config_path = work / "configs" / f"{run['run_id']}.yml"
    config_path.write_text(flat_config_text(run), encoding="utf-8")
    output_root = work / "model" / run["run_id"]
    command = [sys.executable, str(RUN_MODEL), "--binary", args.binary, "--build-info", args.build_info,
               "--config", str(config_path), "--trace", str(trace["trace"]),
               "--trace-manifest", str(trace["manifest_path"]), "--output-root", str(output_root),
               "--full-check-every", str(full_check_every)]
    if cxl_traffic:
        command.append("--cxl-traffic")
    process = subprocess.run(command, capture_output=True, text=True)
    outcome = {"run": run, "trace": trace}
    results = sorted(output_root.glob("*/result.json"))
    if process.returncode == 0 and len(results) == 1:
        outcome["result_path"] = results[0]
        outcome["result"] = json.loads(results[0].read_text(encoding="utf-8"))
    else:
        failure_files = sorted(output_root.glob("*/failure.json"))
        failure = (json.loads(failure_files[0].read_text(encoding="utf-8")) if failure_files
                   else {"stage": "runner", "message": process.stderr.strip()})
        outcome["failure"] = {"run_id": run["run_id"], "stage": failure["stage"],
                              "message": failure["message"],
                              "path": str(failure_files[0]) if failure_files else str(output_root)}
    return outcome


def run_experiment(experiment, base, base_config_path, args, work):
    runs = expand(experiment, base)
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        pairs = [(w, s) for w in experiment["workloads"] for s in experiment["seeds"]]
        traces = dict(zip(pairs, pool.map(
            lambda pair: generate_trace(*pair, base_config_path, work), pairs)))
        print(f"generated {len(traces)} traces; running {len(runs)} configurations "
              f"with {args.jobs} jobs", flush=True)
        futures = [pool.submit(run_one, run, traces[(run["workload"], run["seed"])], args,
                               experiment["full_check_every"], work,
                               experiment.get("cxl_traffic", False)) for run in runs]
        outcomes = []
        for done, future in enumerate(futures, 1):  # in run order, so tables are stable
            outcomes.append(future.result())
            outcome = outcomes[-1]
            print(f"[{done}/{len(runs)}] {outcome['run']['run_id']} "
                  f"{'FAILED' if 'failure' in outcome else 'ok'}", flush=True)
    return outcomes


# -- aggregation -------------------------------------------------------------

def flatten_counters(counters, prefix=""):
    """Counter names with nested objects joined by dots, e.g. traffic_by_link.cache_to_directory.messages."""
    flat = {}
    for name, value in counters.items():
        if isinstance(value, dict):
            flat.update(flatten_counters(value, f"{prefix}{name}."))
        else:
            flat[f"{prefix}{name}"] = value
    return flat


def display_path(path):
    path = Path(path).resolve()
    return str(path.relative_to(ROOT)) if ROOT in path.parents else str(path)


def raw_row(outcome):
    """One raw.csv row: run description, counters as the model reported them, trace statistics."""
    run, result, manifest = outcome["run"], outcome["result"], outcome["trace"]["manifest"]
    config = result["configuration"]
    row = {
        "workload": run["workload"], "pattern": manifest["pattern"],
        "preset_sha256": manifest["preset"]["sha256"], "seed": run["seed"],
        "mode": config["mode"], "read_grant": config["read_grant"], "budget": run["budget"],
        "budget_bits": run["budget_bits"],
        "L": "" if config["mode"] == "region" else config["directory_line_entries"],
        "E": "" if config["mode"] == "line" else config["directory_region_entries"],
        "tracking_bits": tracking_bits(config), "completed_records": result["completed_records"],
        "backend": result["backend"], "full_check_every": result["provenance"]["full_check_every"],
        "trace_sha256": manifest["trace"]["sha256"],
    }
    row.update(flatten_counters(result["counters"]))
    if "cxl_traffic" in result:
        traffic = result["cxl_traffic"]
        row.update(flatten_counters(traffic, "cxl_traffic."))
        events = traffic["events_by_opcode"]
        row["cxl_traffic.requests"] = sum(events[op][cause]
                                          for op in ("GetS", "GetM") for cause in CAUSES)
        row["cxl_traffic.snoops"] = sum(events[op][cause]
                                       for op in ("ProbeS", "ProbeI") for cause in CAUSES)
        row["cxl_traffic.replacement_snoops"] = sum(
            events[op][cause] for op in ("ProbeS", "ProbeI")
            for cause in ("directory_replacement", "split_replacement"))
    for name, value in manifest["trace_statistics"].items():
        if isinstance(value, list):
            row.update({f"trace_{name}_agent{i}": v for i, v in enumerate(value)})
        else:
            row[f"trace_{name}"] = value
    row["result_path"] = display_path(outcome["result_path"])
    return row


def per_1k_metrics(row):
    return PER_1K + tuple(metric for _, metric in CXL_HEADLINE if metric in row)


def derived(row):
    """Per-1,000-operation numbers and peak occupancy over capacity for one run."""
    operations = row["read_ops"] + row["write_ops"]
    totals = {
        "invalidated_lines.total": sum(row[f"invalidated_lines.{c}"] for c in CAUSES),
        "dirty_writeback_lines.total": sum(row[f"dirty_writeback_lines.{c}"] for c in CAUSES),
        "directory_evictions.total": row["line_directory_evictions"] + row["region_directory_evictions"],
    }
    numbers = {}
    for name in per_1k_metrics(row):
        count = totals[name] if name in totals else row[name]
        numbers[f"{name}_per_1k"] = 1000 * count / operations if operations else None
    numbers["peak_line_over_capacity"] = (
        row["peak_line_entries_live"] / row["L"] if row["L"] != "" else None)
    numbers["peak_region_over_capacity"] = (
        row["peak_region_entries_live"] / row["E"] if row["E"] != "" else None)
    return numbers


def spread(values):
    values = [v for v in values if v is not None]
    if not values:
        return {"median": None, "min": None, "max": None}
    return {"median": statistics.median(values), "min": min(values), "max": max(values)}


def summarize(rows):
    """Median, min, and max over seeds per (workload, mode, grant, budget), plus ratios to line mode."""
    groups = {}
    for row in rows:
        groups.setdefault((row["workload"], row["mode"], row["read_grant"], row["budget"]),
                          []).append(row)
    summary = {}
    for key, members in groups.items():
        numbers = [derived(row) for row in members]
        entry = {"workload": key[0], "mode": key[1], "read_grant": key[2], "budget": key[3],
                 "seeds": len(members), "tracking_bits": members[0]["tracking_bits"]}
        for name in PEAKS + tuple(f"{n}_per_1k" for n in per_1k_metrics(members[0])):
            for stat, value in spread([n[name] for n in numbers]).items():
                entry[f"{name}_{stat}"] = value
        summary[key] = entry
    for (workload, mode, grant, budget), entry in summary.items():
        metrics = per_1k_metrics(groups[(workload, mode, grant, budget)][0])
        line = summary.get((workload, "line", grant, budget))
        entry["tracking_bits_ratio_to_line"] = ratio(entry["tracking_bits"],
                                                     line["tracking_bits"] if line else None)
        for name in metrics:
            column = f"{name}_per_1k"
            entry[f"{column}_ratio_to_line"] = ratio(
                entry[f"{column}_median"], line[f"{column}_median"] if line else None)
    return list(summary.values())


def ratio(value, line_value):
    if value is None or not line_value:
        return None
    return value / line_value


def fmt(value):
    if value is None:
        return ""
    if isinstance(value, float):
        return f"{value:.6g}"
    return str(value)


def write_csv(path, rows):
    columns = list(rows[0]) if rows else []
    with open(path, "w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(columns)
        for row in rows:
            writer.writerow([fmt(row[c]) for c in columns])


def summary_markdown(experiment_name, command, rows, summary, failures):
    text = [
        f"# Mode comparison: {experiment_name}", "",
        "Synthetic workloads, model only (`backend: model`); not application executions. "
        "Counts are per 1,000 READ+WRITE records, median over seeds. Tracking bits are "
        "provisioned storage of the active tables "
        "([metrics](../../docs/metrics.md#configured-metadata-storage)). "
        "Min, max, and ratios to line mode are in summary.csv.", "",
        f"Command: `{command}`", "",
    ]
    headline = HEADLINE
    if rows and "cxl_traffic.requests" in rows[0]:
        headline += CXL_HEADLINE
        text += ["CXL.cache columns count modeled coherence events and payload bytes.", ""]
    heads = ["grant", "budget", "mode", "L / E", "tracking bits"] + [h for h, _ in headline]
    raw_by_key = {(r["workload"], r["mode"], r["read_grant"], r["budget"]): r for r in rows}
    for workload in dict.fromkeys(e["workload"] for e in summary):
        stats = {}
        for row in rows:
            if row["workload"] == workload:
                stats[row["seed"]] = row
        medians = ", ".join(
            f"{name.replace('_', ' ')} {fmt(statistics.median(r[f'trace_{name}'] for r in stats.values()))}"
            for name in TRACE_STAT_HEADLINE)
        text += [f"## {workload}", "",
                 f"Trace statistics (median over seeds, {next(iter(stats.values()))['trace_region_lines']}-line "
                 f"regions): {medians}.", "",
                 "| " + " | ".join(heads) + " |", "|" + " --- |" * len(heads)]
        for entry in (e for e in summary if e["workload"] == workload):
            sample = raw_by_key[(workload, entry["mode"], entry["read_grant"], entry["budget"])]
            cells = [entry["read_grant"], entry["budget"], entry["mode"],
                     f"{sample['L'] or '-'} / {sample['E'] or '-'}", entry["tracking_bits"]]
            cells += [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in headline]
            text.append("| " + " | ".join(str(c) for c in cells) + " |")
        text.append("")
    if failures:
        text += ["## Failed runs (excluded from the tables)", ""]
        text += [f"- {f['run_id']}: {f['stage']}: {f['message']} ({f['path']})" for f in failures]
        text.append("")
    return "\n".join(text)


def git_state():
    state = {"commit": None, "modified": None}
    try:
        def git(*arguments):
            return subprocess.run(["git", *arguments], cwd=ROOT, capture_output=True, text=True,
                                  check=True).stdout.strip()
        state["commit"] = git("rev-parse", "HEAD")
        state["modified"] = bool(git("status", "--porcelain"))
    except (OSError, subprocess.CalledProcessError):
        pass
    return state


def write_results(results_dir, experiment_path, experiment, outcomes, command, args, timing):
    results_dir.mkdir(parents=True, exist_ok=True)
    successes = [o for o in outcomes if "result" in o]
    failures = [o["failure"] for o in outcomes if "failure" in o]
    rows = [raw_row(o) for o in successes]
    summary = summarize(rows)
    name = results_dir.name
    if rows:
        write_csv(results_dir / "raw.csv", rows)
        write_csv(results_dir / "summary.csv", summary)
        (results_dir / "summary.md").write_text(
            summary_markdown(name, command, rows, summary, failures), encoding="utf-8")
    shutil.copyfile(experiment_path, results_dir / "experiment.yml")
    build_info = Path(args.build_info).read_bytes()
    details = {
        "experiment": {"name": name, "path": str(experiment_path),
                       "sha256": hashlib.sha256(Path(experiment_path).read_bytes()).hexdigest()},
        "command": command, "backend": "model", "synthetic": True,
        "full_check_every": experiment["full_check_every"], "jobs": args.jobs,
        "runs": len(outcomes), "completed": len(successes), "failures": failures,
        "started_utc": timing["started"], "wall_seconds": round(timing["wall"], 1),
        "python": platform.python_version(), "git": git_state(),
        "model_binary": display_path(args.binary),
        "model_build_info_sha256": hashlib.sha256(build_info).hexdigest(),
        "model_build_info": json.loads(build_info),
        "per_run_details": "each result.json (raw.csv result_path) has the run's provenance",
    }
    (results_dir / "run-details.json").write_text(
        json.dumps(details, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return len(successes), failures


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--experiment", required=True)
    parser.add_argument("--binary", required=True)
    parser.add_argument("--build-info", required=True)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--work-root", default="runs/compare")
    parser.add_argument("--results-root", default="results")
    args = parser.parse_args(argv)
    # Each job runs one single-threaded generator or model process: at most 8 of
    # them, on the same 8 CPUs as the RTL regression, so the two together stay
    # within the lab machine's 8 cores (AGENTS.md "Concurrent agents").
    if not 1 <= args.jobs <= rtl_test.MAX_JOBS:
        parser.error(f"--jobs takes 1 to {rtl_test.MAX_JOBS}")
    if rtl_test.pin_process() is None:
        parser.error(f"could not pin to {rtl_test.MAX_JOBS} CPUs")
    argv = sys.argv[1:] if argv is None else argv
    command = shlex.join(["python", "scripts/compare_modes.py", *argv])

    experiment = load_experiment(args.experiment)
    base_config_path = ROOT / experiment["base_config"]
    base = read_flat_config(base_config_path)
    name = Path(args.experiment).stem
    work = Path(args.work_root).resolve() / name
    shutil.rmtree(work, ignore_errors=True)  # generated output only; runs are never reused
    for sub in ("traces", "configs", "model"):
        (work / sub).mkdir(parents=True)
    args.binary, args.build_info = str(Path(args.binary).resolve()), str(Path(args.build_info).resolve())

    started = datetime.datetime.now(datetime.timezone.utc)
    clock = time.monotonic()
    outcomes = run_experiment(experiment, base, base_config_path, args, work)
    timing = {"started": started.isoformat(timespec="seconds"), "wall": time.monotonic() - clock}
    completed, failures = write_results(Path(args.results_root) / name, Path(args.experiment),
                                        experiment, outcomes, command, args, timing)
    print(f"{completed} of {len(outcomes)} runs completed in {timing['wall']:.1f} s; "
          f"results in {Path(args.results_root) / name}")
    for failure in failures:
        print(f"FAILED {failure['run_id']}: {failure['stage']}: {failure['message']}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
