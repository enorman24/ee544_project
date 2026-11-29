#!/usr/bin/env python3
"""Run one trace and configuration in the RTL and save its result with run details.

The saved RTL result of docs/metrics.md (Saved RTL results). Run through
`make rtl-run`, which holds the checkout's simulation locks and passes the
simulator's Make variables. This script captures the configuration and trace
into the run directory, builds the line_trace simv (make sim-build, SIM_DEBUG=0)
and hashes its inputs before and after the build, then runs the simv on the
captured inputs with the run directory as its working directory, where the
testbench writes sim.log and result.json. Only a passing, checked run keeps
result.json, with its run details added; any failure writes failure.json instead.
"""

import argparse
import datetime
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys

import model_build_info
import rtl_test
from run_model import PROVENANCE_VERSION, RunFailure, capture, check_trace_manifest, write_atomic

ROOT = Path(__file__).resolve().parent.parent
PASS_TOKEN = "DGC_RESULT: PASS"
# dgc_cfg_pkg.sv records the SHA-256 of the configuration it was generated from.
PACKAGE_SHA = re.compile(r'CFG_SHA256\s*=\s*"([0-9a-f]{64})"')
# compile.log's banner, such as "Version Q-2020.03-SP1_Full64".
VCS_VERSION = re.compile(r"\bVersion (\S+)")
# What dgc_finish wrote, renamed so a failed run never leaves a result.json.
REJECTED_RESULT = "rejected-result.json"


def build_command(config):
    """make sim-build for line_trace with config, as the regression builds it."""
    return rtl_test.build_command(rtl_test.Case("rtl-run", "line_trace", "directed", config=config))


def relative_inputs(paths):
    """The build inputs as distinct paths relative to ROOT, as hash_files wants them."""
    relative = set()
    for path in paths:
        name = os.path.relpath(os.path.normpath(ROOT / path), ROOT)
        if name.startswith(".."):
            raise RunFailure("build_inputs", f"{path}: build input outside the repository")
        relative.add(name)
    return sorted(relative)


def hash_inputs(paths):
    try:
        return model_build_info.hash_files(ROOT, paths)
    except OSError as error:
        raise RunFailure("build_inputs", f"cannot hash a build input: {error}") from error


def build(run_dir, args, provenance):
    """Build the simv; record its executable, the VCS version, flags and input hashes."""
    # The generated package is a build product: hashed after the build only.
    package = relative_inputs([args.config_package])[0]
    inputs = [path for path in relative_inputs(shlex.split(args.build_inputs)) if path != package]
    before = hash_inputs(inputs)
    command = build_command(args.config)
    provenance["invocation"]["build_argv"] = command
    with open(run_dir / "build.log", "wb") as log:
        process = subprocess.run(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT)
    if process.returncode != 0:
        raise RunFailure("build", f"make sim-build exited with status {process.returncode} (build.log)",
                         returncode=process.returncode)
    after = hash_inputs(inputs)
    if after != before:
        changed = [old["path"] for old, new in zip(before, after) if old != new]
        raise RunFailure("build_inputs", "build inputs changed during the build", changed=changed)

    try:
        package_text = (ROOT / package).read_text(encoding="utf-8")
        compile_log = (Path(args.simv).parent / "compile.log").read_text(encoding="utf-8", errors="replace")
    except OSError as error:
        raise RunFailure("build", f"cannot read a build product: {error}") from error
    match = PACKAGE_SHA.search(package_text)
    config_sha = provenance["inputs"]["config"]["sha256"]
    if not match or match.group(1) != config_sha:
        raise RunFailure("config_package", f"{package} was not generated from the captured configuration",
                         package_sha256=match.group(1) if match else None, config_sha256=config_sha)
    version = VCS_VERSION.search(compile_log)
    _, provenance["inputs"]["simulator"] = capture(run_dir, "simv", args.simv, copy=False)
    files = sorted(before + hash_inputs([package]), key=lambda f: f["path"])
    compiler = {"path": args.vcs, "version": version.group(1) if version else None}
    flags = {"vcs": shlex.split(args.vcs_flags)}
    provenance["build"] = {
        "schema_version": model_build_info.SCHEMA_VERSION,
        "aggregate_sha256": model_build_info.aggregate(files, compiler, flags),
        "simulator": compiler,
        "flags": flags,
        "files": files,
        "source_revision": model_build_info.source_revision(ROOT),
    }


def simulate(run_dir, args, provenance):
    argv = [str(Path(args.simv).resolve()), f"+ntb_random_seed={args.seed}",
            f"+config={run_dir / 'config.yml'}", f"+trace={run_dir / 'input.trace'}", "-l", "sim.log"]
    provenance["invocation"]["simulator_argv"] = argv
    try:
        process = subprocess.run(argv, cwd=run_dir, capture_output=True)
    except OSError as error:
        raise RunFailure("simulation", f"cannot start the simv: {error}") from error
    (run_dir / "stdout.log").write_bytes(process.stdout)
    (run_dir / "stderr.log").write_bytes(process.stderr)
    log = (run_dir / "sim.log").read_text(errors="replace") if (run_dir / "sim.log").exists() else ""
    if process.returncode != 0 or not any(line.startswith(PASS_TOKEN) for line in log.splitlines()):
        raise RunFailure("simulation", rtl_test.first_error(log), returncode=process.returncode)
    try:
        return json.loads((run_dir / "result.json").read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RunFailure("result", f"no readable result.json from dgc_finish: {error}") from error


def check_result(result, args, generator):
    """The run-specific checks; the testbench already compared every counter with the model."""
    if not isinstance(result, dict) or result.get("backend") != "rtl" or result.get("status") != "success":
        raise RunFailure("result", "result.json is not a successful RTL result")
    if result.get("rtl", {}).get("simulation_seed") != args.seed:
        raise RunFailure("result", f"rtl.simulation_seed is not SEED {args.seed}")
    if generator is None:
        return
    # As run_model.py checks a model run, with no warm-up: the RTL counts every record.
    configuration = result["configuration"]
    if generator["geometry"]["line_bytes"] != configuration["line_bytes"]:
        raise RunFailure("trace_manifest", f"trace was generated for line_bytes "
                         f"{generator['geometry']['line_bytes']}, run uses {configuration['line_bytes']}")
    for field in ("agent_count", "cpu_agents"):
        if generator["agents"][field] != configuration[field]:
            raise RunFailure("trace_manifest", f"trace was generated with {field} "
                             f"{generator['agents'][field]}, run uses {configuration[field]}")
    counted = {op: result["counters"][f"{op.lower()}_ops"] for op in ("READ", "WRITE", "HANDOFF")}
    if counted != generator["record_counts"]:
        raise RunFailure("trace_manifest", "manifest record_counts differ from the replay",
                         manifest=generator["record_counts"], replay=counted)


def execute(run_dir, args, provenance):
    inputs = provenance["inputs"]
    _, inputs["config"] = capture(run_dir, "config.yml", args.config)
    trace, inputs["trace"] = capture(run_dir, "input.trace", args.trace)
    generator = None
    if args.trace_manifest is not None:
        manifest, inputs["trace_manifest"] = capture(run_dir, "trace.manifest.json", args.trace_manifest)
        generator = check_trace_manifest(manifest, trace)
        provenance["trace_generator"] = generator
    build(run_dir, args, provenance)
    result = simulate(run_dir, args, provenance)
    check_result(result, args, generator)
    provenance["config_seed"] = result["configuration"]["seed"]
    return result


def make_variable(text):
    name, equals, value = text.partition("=")
    if not equals or not name:
        raise argparse.ArgumentTypeError(f"expected NAME=VALUE, not {text!r}")
    return name, value


def run_name(text):
    if not text or text in (".", "..") or "/" in text:
        raise argparse.ArgumentTypeError(f"a run name is one directory name, not {text!r}")
    return text


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", required=True)
    parser.add_argument("--trace", required=True)
    parser.add_argument("--trace-manifest", help="generator or real-trace manifest.json for --trace")
    parser.add_argument("--seed", type=int, required=True, help="memory-timing seed (+ntb_random_seed)")
    parser.add_argument("--root", required=True, help="output root; the run directory is <root>/<name>")
    parser.add_argument("--name", type=run_name, help="run directory name (default: <UTC time>-<trace>-"
                                                      "<config>-seed<seed>)")
    parser.add_argument("--replace", action="store_true", help="replace an existing run directory")
    parser.add_argument("--simv", required=True)
    parser.add_argument("--config-package", required=True, help="the build's generated dgc_cfg_pkg.sv")
    parser.add_argument("--vcs", required=True)
    parser.add_argument("--vcs-flags", required=True)
    parser.add_argument("--build-inputs", required=True, help="the simv's build inputs, space separated")
    parser.add_argument("--make-variable", type=make_variable, action="append", default=[],
                        metavar="NAME=VALUE", help="a Make variable to record in the run details")
    args = parser.parse_args(argv)

    started = datetime.datetime.now(datetime.timezone.utc)
    name = args.name or (f"{started.strftime('%Y%m%dT%H%M%SZ')}-{Path(args.trace).stem}-"
                         f"{Path(args.config).stem}-seed{args.seed}")
    run_dir = (Path(args.root) / name).resolve()
    if run_dir.exists():
        if not args.replace:
            print(f"rtl_run: {run_dir} exists; choose another RTL_RUN_NAME or set RTL_RUN_REPLACE=1",
                  file=sys.stderr)
            return 2
        # Only an earlier run's directory, never a directory named by mistake.
        if not any((run_dir / f).is_file() for f in ("result.json", "failure.json")):
            print(f"rtl_run: {run_dir} holds no result.json or failure.json; not replacing it", file=sys.stderr)
            return 2
        shutil.rmtree(run_dir)
    try:
        run_dir.mkdir(parents=True)
    except OSError as error:
        print(f"rtl_run: cannot create {run_dir}: {error}", file=sys.stderr)
        return 1

    provenance = {
        "schema_version": PROVENANCE_VERSION,
        "run_id": run_dir.name,
        "run_utc": started.isoformat(timespec="seconds"),
        "invocation": {"argv": [sys.executable] + sys.argv, "cwd": os.getcwd(),
                       "make_variables": dict(args.make_variable)},
        "python": {"version": platform.python_version(), "executable": sys.executable},
        "inputs": {},
        "trace_generator": "unspecified",
    }
    try:
        result = execute(run_dir, args, provenance)
        result["provenance"] = provenance
        write_atomic(run_dir / "result.json", json.dumps(result, indent=2) + "\n")
    except (RunFailure, OSError) as error:
        stage = getattr(error, "stage", "io")
        if (run_dir / "result.json").exists():
            os.replace(run_dir / "result.json", run_dir / REJECTED_RESULT)
        failure = {"schema_version": PROVENANCE_VERSION, "status": "failure", "stage": stage,
                   "message": str(error), "context": getattr(error, "context", {}),
                   "provenance": provenance}
        try:
            write_atomic(run_dir / "failure.json", json.dumps(failure, indent=2) + "\n")
        except OSError:
            pass
        print(f"rtl_run: {stage} failed: {error} (logs and captured inputs in {run_dir})", file=sys.stderr)
        return 1
    print(run_dir / "result.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
