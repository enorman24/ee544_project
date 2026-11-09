#!/usr/bin/env python3
"""RTL regression: run every RTL test through `make sim`, keep each case's
logs, and report PASS or FAIL per case.

Cases:
- the flow and package checks: smoke, pkg_check on three configs, dpi_check;
- the hand-written line test traces (producer/consumer, eviction, boundaries),
  each with its config and several memory-timing seeds;
- the hand-written region test traces, and the line test traces replayed in
  region mode, each with its config and the same seeds;
- the four tiny synthetic workload presets, generated here with
  default.yml and seed 0, replayed on that config, the small-capacity
  line-pressure.yml, region-default.yml and region-evict.yml, with the
  same seeds.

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
PRESETS = ("handoff-tiny", "bulk_shared-tiny", "gemm-tiny", "llm_decode-tiny")
PRESET_CONFIGS = ("configs/default.yml", "configs/line-pressure.yml",
                  "configs/region-default.yml", "configs/region-evict.yml")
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


@dataclass
class Case:
    name: str
    test: str
    kind: str  # "flow", "directed" (hand-written) or "synthetic" (generated preset)
    seed: int = 1
    config: str | None = None
    trace: str | None = None
    manifest: str | None = None
    result: dict = field(default_factory=dict)


def generate_presets() -> dict[str, Path]:
    """Generate the tiny presets into build/rtl-test/traces; return name -> dir."""
    shutil.rmtree(TRACE_ROOT, ignore_errors=True)
    TRACE_ROOT.mkdir(parents=True)
    dirs = {}
    for preset in PRESETS:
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
    for preset in PRESETS:
        directory = preset_dirs[preset]
        for config in PRESET_CONFIGS:
            for seed in SEEDS:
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
    case.result["_status"] = "PASS" if passed else "FAIL"
    if not passed:
        case.result["_error"] = first_error(sim_log or proc.stdout + proc.stderr)
        write_repro(case, out)
    return passed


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
