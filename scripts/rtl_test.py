#!/usr/bin/env python3
"""RTL regression: run every RTL test through `make sim`, keep each case's
logs, and report PASS or FAIL per case.

Cases:
- the flow and package checks: smoke, pkg_check on three configs, dpi_check;
- the hand-written line test traces (producer/consumer, eviction, boundaries),
  each with its config and several memory-timing seeds;
- the hand-written region test traces, and the line test traces replayed in
  region mode, each with its config and the same seeds;
- the hand-written dual test traces and the three line test traces on the
  dual configs, with the same seeds; these also check the result counters
  against the hand values below;
- the tiny synthetic workload presets, generated here with default.yml and
  seed 0, with the same memory-timing seeds. handoff, bulk_shared, gemm and
  llm_decode replay on default.yml, the small-capacity line-pressure.yml,
  region-default.yml and region-evict.yml, and dual-default.yml,
  dual-small-l.yml and dual-small-e.yml. sparse_gather, flag_queue and read_shared
  replay on default.yml, region-default.yml and dual-default.yml. The random stress
  test replays on line-evict.yml, region-evict.yml, region-one-slot.yml,
  dual-small-l.yml, dual-small-e.yml and dual-one-slot.yml, and on
  line-evict-exclusive.yml, region-evict-exclusive.yml and
  dual-small-l-exclusive.yml;
- the exclusive read grant (decision 0006): the exclusive-* test traces on
  line-exclusive.yml, region-exclusive.yml and dual-exclusive.yml, with the
  hand values below, then every other directed trace and tiny preset (except
  random) on the three exclusive configs at one seed.

Each case's make output, sim.log and result.json go to runs/rtl-test/<case>/,
and runs/rtl-test/summary.json lists every case with its outcome and, for
model-linked runs, the recorded simulation seed, F and watchdog. A failing
case doesn't stop the others; the exit status is 1 if any failed. A failure
at a named seq also saves repro.trace (the trace through that record) and
prints the command that replays it. Every
number is from a synthetic workload or a hand-written test trace, on the RTL
backend checked against the model.

Run through Make: `make rtl-test` (or `make rtl-test RTL_TEST_FILTER=evict`).
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "runs" / "rtl-test"
TRACE_ROOT = ROOT / "build" / "rtl-test" / "traces"

# VCS runs +ntb_random_seed=0 as seed 1, so the seeds start at 1.
SEEDS = (1, 2, 3)
PRESET_CONFIGS = ("configs/default.yml", "configs/line-pressure.yml",
                  "configs/region-default.yml", "configs/region-evict.yml")
# The three new comparison patterns run on one config per mode. The random stress
# test runs only on the small-capacity configs, where its 24-line pool forces
# cache, line-entry and region-entry replacements.
SPARSE_CONFIGS = ("configs/default.yml", "configs/region-default.yml", "configs/dual-default.yml")
RANDOM_CONFIGS = ("configs/line-evict.yml", "configs/region-evict.yml",
                  "configs/region-one-slot.yml", "configs/dual-small-l.yml",
                  "configs/dual-small-e.yml", "configs/dual-one-slot.yml",
                  "configs/line-evict-exclusive.yml", "configs/region-evict-exclusive.yml",
                  "configs/dual-small-l-exclusive.yml")
GENERATION_CONFIG = "configs/default.yml"
TEST_TRACES = (
    ("producer-consumer-v1", "configs/default.yml"),
    ("line-evict-v1", "configs/line-evict.yml"),
    ("line-boundary-v1", "configs/default.yml"),
)
# Expected counters for these are in workloads/tests/README.md (Region mode).
REGION_TEST_TRACES = (
    ("region-read-sharing-v1", "configs/region-default.yml"),
    ("region-collateral-downgrade-v1", "configs/region-default.yml"),
    ("region-false-invalidation-v1", "configs/region-default.yml"),
    ("region-upgrade-promotion-v1", "configs/region-default.yml"),
    ("region-owner-miss-v1", "configs/region-default.yml"),
    ("region-release-v1", "configs/region-evict.yml"),
    ("region-table-evict-v1", "configs/region-evict.yml"),
    ("region-boundary-v1", "configs/region-default.yml"),
    ("region-last-dirty-release-v1", "configs/region-one-slot.yml"),
    ("region-write-miss-promotion-v1", "configs/region-default.yml"),
    ("region-reverse-dirty-v1", "configs/region-default.yml"),
    ("region-requester-victim-v1", "configs/region-one-entry.yml"),
    ("producer-consumer-v1", "configs/region-default.yml"),
    ("line-evict-v1", "configs/region-evict.yml"),
    ("line-boundary-v1", "configs/region-default.yml"),
    ("line-boundary-v1", "configs/region-r1-one-slot.yml"),
    ("line-evict-v1", "configs/region-r1-evict.yml"),
)
# Hand-calculated counters (workloads/tests/README.md, Dual mode), copied from
# the model's replay test, never from an RTL run. Each row is the 28 result
# counters in result-JSON order: the 12 scalars through downgraded_lines, then
# invalidated_lines and dirty_writeback_lines by cause (coherence,
# cache_replacement, directory_replacement, split_replacement), then false
# invalidations through split_owner_transfers.
DUAL_TEST_TRACES = {
    ("dual-private-v1", "configs/dual-default.yml"):
        (3, 2, 0, 1, 2, 2, 0, 2, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("dual-split-read-v1", "configs/dual-default.yml"):
        (1, 3, 0, 0, 1, 3, 0, 3, 0, 3, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-split-write-v1", "configs/dual-default.yml"):
        (1, 3, 0, 1, 0, 3, 0, 3, 0, 3, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-split-absent-v1", "configs/dual-default.yml"):
        (2, 2, 0, 1, 0, 2, 1, 3, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0),
    ("dual-line-precedence-v1", "configs/dual-default.yml"):
        (1, 3, 0, 0, 0, 4, 0, 4, 0, 4, 2, 1, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-release-v1", "configs/dual-one-slot.yml"):
        (2, 1, 0, 0, 0, 3, 0, 3, 1, 3, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0),
    ("dual-split-empties-v1", "configs/dual-default.yml"):
        (2, 2, 0, 0, 1, 3, 0, 3, 0, 3, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-region-evict-v1", "configs/dual-small-e.yml"):
        (4, 3, 0, 1, 0, 6, 0, 6, 0, 6, 3, 1, 0, 0, 3, 0, 1, 0, 2, 0, 0, 0, 0, 2, 1, 1, 1, 1),
    ("dual-split-victim-v1", "configs/dual-small-l.yml"):
        (2, 3, 0, 0, 0, 5, 0, 5, 0, 5, 3, 1, 1, 0, 0, 1, 2, 0, 0, 1, 0, 0, 1, 0, 1, 1, 2, 2),
    ("producer-consumer-v1", "configs/dual-default.yml"):
        (3, 2, 2, 1, 0, 3, 1, 4, 0, 4, 2, 2, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("line-evict-v1", "configs/dual-default.yml"):
        (11, 4, 0, 5, 0, 9, 1, 10, 0, 10, 4, 4, 1, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 4, 1, 4, 3),
    ("line-boundary-v1", "configs/dual-default.yml"):
        (9, 9, 2, 6, 6, 5, 1, 6, 0, 6, 3, 3, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 2),
}
# Hand-calculated counters (workloads/tests/README.md, Exclusive read grant),
# same 28-value row format as DUAL_TEST_TRACES. The four shared-scenario traces
# run on all three exclusive configs.
EXCLUSIVE_CONFIGS = ("configs/line-exclusive.yml", "configs/region-exclusive.yml",
                     "configs/dual-exclusive.yml")
EXCLUSIVE_TEST_TRACES = {
    ("exclusive-private-v1", "configs/line-exclusive.yml"):
        (1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-private-v1", "configs/region-exclusive.yml"):
        (1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-private-v1", "configs/dual-exclusive.yml"):
        (1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-read-v1", "configs/line-exclusive.yml"):
        (2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-read-read-v1", "configs/region-exclusive.yml"):
        (2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-read-v1", "configs/dual-exclusive.yml"):
        (2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("exclusive-read-write-v1", "configs/line-exclusive.yml"):
        (1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-read-write-v1", "configs/region-exclusive.yml"):
        (1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-write-v1", "configs/dual-exclusive.yml"):
        (1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("exclusive-read-write-read-v1", "configs/line-exclusive.yml"):
        (2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-read-write-read-v1", "configs/region-exclusive.yml"):
        (2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-write-read-v1", "configs/dual-exclusive.yml"):
        (2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("exclusive-region-collateral-v1", "configs/region-exclusive.yml"):
        (4, 0, 0, 1, 0, 3, 0, 3, 0, 3, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0),
    ("exclusive-dual-split-v1", "configs/dual-exclusive.yml"):
        (2, 2, 0, 1, 1, 2, 0, 2, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0),
}
# Every existing directed trace (hand counts exist only for the shared grant) and
# tiny preset (except random) replays on the three exclusive configs, checked
# against the model only. One seed keeps the regression's run time down.
EXCLUSIVE_REPLAY_SEEDS = (1,)
EXCLUSIVE_REPLAY_TRACES = tuple(dict.fromkeys(
    [trace for trace, _ in TEST_TRACES + REGION_TEST_TRACES + tuple(DUAL_TEST_TRACES)]))
DUAL_PRESET_CONFIGS = ("configs/dual-default.yml", "configs/dual-small-l.yml", "configs/dual-small-e.yml")
PRESET_RUNS = {
    "handoff-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "bulk_shared-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "gemm-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "llm_decode-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "sparse_gather-tiny": SPARSE_CONFIGS,
    "flag_queue-tiny": SPARSE_CONFIGS,
    "read_shared-tiny": SPARSE_CONFIGS,
    "random-tiny": RANDOM_CONFIGS,
}


@dataclass
class Case:
    name: str
    test: str
    kind: str  # "flow", "directed" (hand-written) or "synthetic" (generated preset)
    seed: int = 1
    config: str | None = None
    trace: str | None = None
    manifest: str | None = None
    expected: tuple[int, ...] | None = None  # hand-calculated counters, directed dual cases
    result: dict = field(default_factory=dict)


def generate_presets() -> dict[str, Path]:
    """Generate the tiny presets into build/rtl-test/traces; return name -> dir."""
    shutil.rmtree(TRACE_ROOT, ignore_errors=True)
    TRACE_ROOT.mkdir(parents=True)
    dirs = {}
    for preset in PRESET_RUNS:
        out = subprocess.run(
            [sys.executable, "workloads/generators/generate.py",
             "--preset", f"workloads/generators/presets/{preset}.yml",
             "--config", GENERATION_CONFIG, "--seed", "0", "--out-root", str(TRACE_ROOT)],
            cwd=ROOT, check=True, capture_output=True, text=True)
        dirs[preset] = Path(out.stdout.strip().splitlines()[-1])
    return dirs


def cases(preset_dirs: dict[str, Path]) -> list[Case]:
    result = [Case("smoke", "smoke", "flow")]
    for config in ("configs/default.yml", "configs/workloads-small.yml",
                   "tb/sim/pkg_check/wide.yml"):
        result.append(Case(f"pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    result.append(Case("dpi_check", "dpi_check", "flow"))
    for trace, config in TEST_TRACES:
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/seed{seed}", "line_trace", "directed", seed, config,
                               f"workloads/tests/{trace}.trace"))
    for trace, config in REGION_TEST_TRACES:
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace"))
    for (trace, config), expected in DUAL_TEST_TRACES.items():
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected))
    for (trace, config), expected in EXCLUSIVE_TEST_TRACES.items():
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected))
    for trace in EXCLUSIVE_REPLAY_TRACES:
        for config in EXCLUSIVE_CONFIGS:
            for seed in EXCLUSIVE_REPLAY_SEEDS:
                result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "directed", seed, config, f"workloads/tests/{trace}.trace"))
    for preset, preset_configs in PRESET_RUNS.items():
        directory = preset_dirs[preset]
        # The random stress test runs only on the small-capacity configs.
        if preset != "random-tiny":
            preset_configs = preset_configs + EXCLUSIVE_CONFIGS
        for config in preset_configs:
            seeds = EXCLUSIVE_REPLAY_SEEDS if config in EXCLUSIVE_CONFIGS else SEEDS
            for seed in seeds:
                result.append(Case(f"preset/{preset}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "synthetic", seed, config, str(directory / "trace"),
                                   str(directory / "manifest.json")))
    return result


def first_error(log: str) -> str:
    lines = log.splitlines()
    for i, line in enumerate(lines):
        if line.startswith("Fatal") or re.match(r"Error-\[", line):
            return " ".join(l.strip() for l in lines[i:i + 2])
    for line in reversed(lines):
        if "FAIL" in line or "rror" in line:
            return line.strip()
    return "no PASS token"


def run_case(case: Case) -> bool:
    out = OUT / case.name
    out.mkdir(parents=True)
    command = ["make", "--no-print-directory", "sim", f"TEST={case.test}", "WAVES=0", f"SEED={case.seed}"]
    if case.config:
        command.append(f"SIM_CONFIG={case.config}")
    if case.trace:
        command.append(f"SIM_TRACE={case.trace}")
    proc = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    (out / "make.log").write_text(proc.stdout + proc.stderr)
    run_dir = ROOT / "runs" / case.test
    for name in ("sim.log", "result.json"):
        if (run_dir / name).exists():
            shutil.copy(run_dir / name, out / name)
    if (out / "result.json").exists():
        case.result = json.loads((out / "result.json").read_text())
    sim_log = (out / "sim.log").read_text() if (out / "sim.log").exists() else ""
    passed = proc.returncode == 0 and any(l.startswith("DGC_RESULT: PASS") for l in sim_log.splitlines())
    if passed and case.expected:
        mismatch = counter_mismatch(case.result.get("counters", {}), case.expected)
        if mismatch:
            case.result["_status"] = "FAIL"
            case.result["_error"] = mismatch
            return False
    case.result["_status"] = "PASS" if passed else "FAIL"
    if not passed:
        case.result["_error"] = first_error(sim_log or proc.stdout + proc.stderr)
        write_repro(case, out)
    return passed


def counter_mismatch(counters: dict, expected: tuple[int, ...]) -> str:
    """Describe the first result counter that differs from the hand value, or ''."""
    actual = []
    for name, value in counters.items():
        if isinstance(value, dict):
            actual.extend((f"{name}.{cause}", count) for cause, count in value.items())
        else:
            actual.append((name, value))
    if len(actual) != len(expected):
        return f"counters: expected {len(expected)} values, got {len(actual)}"
    for (name, got), want in zip(actual, expected):
        if got != want:
            return f"counter {name}: hand value {want}, RTL run {got}"
    return ""


def write_repro(case: Case, out: Path) -> None:
    """For a failure at a named seq, save the trace prefix through that record.

    Records run one at a time and the memory timing comes from the seed, so
    the prefix with the same seed and config replays the same cycles up to
    the failure. This keeps all earlier records; it does not minimize the trace.
    """
    match = re.search(r"\bseq (\d+)\b", case.result.get("_error", ""))
    if not case.trace or not match:
        return
    last = int(match.group(1))
    kept = []
    for line in (ROOT / case.trace).read_text().splitlines():
        fields = line.split()
        if fields and fields[0].isdigit() and int(fields[0]) > last:
            break
        kept.append(line)
    (out / "repro.trace").write_text("\n".join(kept) + "\n")
    case.result["_repro"] = (f"make sim TEST={case.test} SEED={case.seed} SIM_CONFIG={case.config} "
                             f"SIM_TRACE={(out / 'repro.trace').relative_to(ROOT)}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--filter", default="", help="run only cases whose name contains this text")
    args = parser.parse_args()

    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir(parents=True)
    selected = [c for c in cases(generate_presets()) if args.filter in c.name]
    if not selected:
        print(f"rtl-test: no case matches {args.filter!r}", file=sys.stderr)
        return 1

    failures = 0
    for case in selected:
        passed = run_case(case)
        failures += not passed
        rtl = case.result.get("rtl", {})
        detail = (f"{case.result.get('completed_records', '?')} records, seed {rtl.get('simulation_seed')}"
                  if rtl else "")
        line = f"{case.result['_status']}  {case.name}" + (f"  ({detail})" if detail else "")
        if not passed:
            line += f"\n      {case.result['_error']}\n      logs: {OUT / case.name}"
            if "_repro" in case.result:
                line += f"\n      repro: {case.result['_repro']}"
        print(line, flush=True)

    summary = {
        "schema_version": 1,
        "backend": "rtl",
        "note": "directed cases are hand-written traces; synthetic cases are generated workload presets",
        "cases": [{
            "name": c.name, "test": c.test, "kind": c.kind, "mode": c.result.get("mode"),
            "status": c.result["_status"],
            "seed_argument": c.seed, "config": c.config, "trace": c.trace, "trace_manifest": c.manifest,
            "simulation_seed": c.result.get("rtl", {}).get("simulation_seed"),
            "fairness_bound_cycles": c.result.get("rtl", {}).get("fairness_bound_cycles"),
            "watchdog_cycles": c.result.get("rtl", {}).get("watchdog_cycles"),
            "completed_records": c.result.get("completed_records"),
            "error": c.result.get("_error"),
            "repro": c.result.get("_repro"),
        } for c in selected],
    }
    (OUT / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(f"rtl-test: {len(selected) - failures} of {len(selected)} cases passed; summary {OUT / 'summary.json'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
