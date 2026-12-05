#!/usr/bin/env python3
"""Generate a synthetic trace v1 file plus manifest.json from a preset.

usage: generate.py --preset FILE.yml --config RUN.yml --seed N --out-root DIR
                   [--range-policies none|software|uncached]

With --range-policies software or uncached the trace declares each buffer's range,
rounded out to whole buffer_align blocks, by its role: private and data buffers
software, or under uncached data buffers uncached; control buffers stay hardware
(docs/decisions/0021-range-policy.md, Generator roles). The records do not change, and
the manifest adds range_policies and each buffer's role and policy. With none, the
default, the trace and manifest are what they were before range policies.

The preset (full YAML, Python-only) names the pattern and every parameter; no
defaults are hidden. From the flat run configuration the trace uses only
line_bytes, memory_bytes, agent_count and cpu_agents (the agents' roles), never
mode or capacity fields; region_lines feeds only the manifest's trace_statistics. PyYAML is more lenient than the flat-subset C++ parser
(it accepts hex, `_` separators, duplicate keys, and inline comments), so
the C++ parser stays authoritative: replay rejects such a config even when
generation succeeded. Output goes to a new directory under --out-root, which is
never reused. Exit 0 on success (prints the run directory), 1 on invalid
input or a generator-rule violation (nothing is left behind), 2 on usage.
"""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

import yaml

import adversarial
import agentic_colocate
import bfs
import bulk_shared
import copy_offload
import embed_zipf
import flag_queue
import gemm
import handoff
import histogram_merge
import inplace_pad
import llm_decode
import llm_serve_paged
import nic_ring
import partitioned_reuse
import phase_reclaim
import random_stress  # not named random.py, which would shadow the standard library
import read_shared
import sparse_gather
import spmv
import taskq_steal
from dgtrace import GenerationError, Layout, TraceBuilder, is_pow2, rng_stream

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PATTERNS = {"handoff": handoff, "bulk_shared": bulk_shared, "gemm": gemm,
            "llm_decode": llm_decode, "sparse_gather": sparse_gather,
            "flag_queue": flag_queue, "random": random_stress,
            "read_shared": read_shared, "spmv": spmv, "bfs": bfs,
            "partitioned_reuse": partitioned_reuse, "taskq_steal": taskq_steal,
            "embed_zipf": embed_zipf, "llm_serve_paged": llm_serve_paged,
            "agentic_colocate": agentic_colocate, "phase_reclaim": phase_reclaim,
            "adversarial": adversarial, "nic_ring": nic_ring, "copy_offload": copy_offload,
            "histogram_merge": histogram_merge, "inplace_pad": inplace_pad}
COMMON = ("pattern", "max_records", "buffer_align")
VALUE_STREAM = 0
# The declared policy of each role under each --range-policies map; a role it leaves out
# is hardware, which is never declared.
ROLE_POLICIES = {"none": {}, "software": {"private": "software", "data": "software"},
                 "uncached": {"private": "software", "data": "uncached"}}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def load_yaml(path, what):
    try:
        data = yaml.safe_load(Path(path).read_bytes())
    except (OSError, yaml.YAMLError) as e:
        raise GenerationError(f"{what} {path}: {e}")
    if not isinstance(data, dict):
        raise GenerationError(f"{what} {path}: expected a mapping")
    return data


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def check_preset(preset):
    module = PATTERNS.get(preset.get("pattern"))
    if module is None:
        raise GenerationError(f"preset pattern must be one of {sorted(PATTERNS)}")
    expected = set(COMMON) | set(module.PARAMS)
    missing, unknown = expected - set(preset), set(preset) - expected
    if missing or unknown:
        raise GenerationError(f"preset keys: missing {sorted(missing)}, unknown {sorted(unknown)}")
    for key in expected - {"pattern"}:
        if not is_int(preset[key]) or preset[key] < 0:
            raise GenerationError(f"preset {key} must be a non-negative integer")
    if preset["max_records"] < 1:
        raise GenerationError("preset max_records must be at least 1")
    return module


def geometry(config):
    geo = {}
    for key in ("line_bytes", "memory_bytes"):
        if not is_int(config.get(key)):
            raise GenerationError(f"configuration {key} must be an integer")
        geo[key] = config[key]
    if not is_pow2(geo["line_bytes"]) or geo["line_bytes"] < 8:
        raise GenerationError("configuration line_bytes must be a power of two >= 8")
    if not is_pow2(geo["memory_bytes"]) or geo["memory_bytes"] > 1 << 31:
        raise GenerationError("configuration memory_bytes must be a power of two <= 2^31")
    return geo


def agents_of(config):
    """(agent_count, cpu_agents): agents 0..cpu_agents-1 are CPUs, the rest accelerators."""
    agent_count, cpu_agents = config.get("agent_count"), config.get("cpu_agents")
    if not is_int(agent_count) or not 2 <= agent_count <= 16:
        raise GenerationError("configuration agent_count must be an integer from 2 to 16")
    if not is_int(cpu_agents) or not 1 <= cpu_agents <= agent_count:
        raise GenerationError("configuration cpu_agents must be an integer from 1 to agent_count")
    return agent_count, cpu_agents


def region_lines_of(config):
    """Only the trace statistics use region_lines; the trace never depends on it."""
    region_lines = config.get("region_lines")
    if not is_int(region_lines) or not is_pow2(region_lines):
        raise GenerationError("configuration region_lines must be a positive power of two")
    return region_lines


def policy_ranges(layout, line_bytes, range_policies):
    """The trace's (address, size, policy) declarations, in address order, and each buffer's
    policy. A buffer's range is its extent rounded out to whole buffer_align blocks; no two
    buffers share a block, so the ranges never overlap."""
    by_role = ROLE_POLICIES[range_policies]
    missing = sorted(set(layout.buffers) - set(layout.roles))
    if missing:
        raise GenerationError(f"--range-policies needs a role for every buffer; none for {missing}")
    if layout.align % line_bytes:
        raise GenerationError(f"--range-policies needs buffer_align {layout.align} to be a multiple of "
                              f"line_bytes {line_bytes}")
    policies, ranges = {}, []
    for name, buffer in layout.buffers.items():
        policies[name] = by_role.get(layout.roles[name], "hardware")
        if policies[name] != "hardware":
            start = buffer["base"] // layout.align * layout.align
            end = -(-(buffer["base"] + buffer["bytes"]) // layout.align) * layout.align
            ranges.append((start, end - start, policies[name]))
    return sorted(ranges), policies


def build(preset, config, seed, preset_name, range_policies="none"):
    """Return (trace bytes, manifest fields) without touching the filesystem."""
    if range_policies not in ROLE_POLICIES:
        raise GenerationError(f"range_policies must be one of {sorted(ROLE_POLICIES)}")
    if not is_int(seed) or not 0 <= seed < 1 << 32:
        raise GenerationError("seed must be an integer in 0..2^32-1")
    module = check_preset(preset)
    geo = geometry(config)
    region_lines = region_lines_of(config)
    agent_count, cpu_agents = agents_of(config)
    params = {k: preset[k] for k in module.PARAMS}
    b = TraceBuilder(geo["line_bytes"], geo["memory_bytes"], preset["max_records"],
                     rng_stream(seed, VALUE_STREAM),
                     agent_count, cpu_agents)
    layout = Layout(geo["memory_bytes"], preset["buffer_align"], b)
    input_data = module.generate(b, layout, params, seed)  # real-data patterns return details
    pattern = preset["pattern"]
    declarations, policies = [], {}
    if range_policies != "none":
        declarations, policies = policy_ranges(layout, geo["line_bytes"], range_policies)
    # The preset file name stays out of the trace bytes (it is in the
    # manifest), so a renamed copy of a preset yields the same trace.
    data = b.render([
        f"Synthetic {pattern} workload; not an application execution.",
        f"generator {pattern} v{module.VERSION}, seed {seed}; provenance in manifest.json.",
    ], declarations)
    fields = {
        "pattern": pattern,
        "generator_version": module.VERSION,
        "synthetic": True,
        "description": module.DESCRIPTION,
        "preset_name": preset_name,
        "parameters": {k: preset[k] for k in COMMON[1:]} | params,
        "seed": seed,
        "geometry": geo,
        "agents": {"agent_count": agent_count, "cpu_agents": cpu_agents},
        "buffers": layout.buffers,
        "record_counts": dict(b.counts),
        "records": len(b.records),
        "trace_statistics": b.statistics(region_lines) | b.agent_statistics(region_lines),
    }
    if range_policies != "none":
        fields["range_policies"] = range_policies
        fields["buffers"] = {name: dict(buffer, role=layout.roles[name], policy=policies[name])
                             for name, buffer in layout.buffers.items()}
    if input_data is not None:
        fields["input_data"] = input_data
    return data, fields


def source_identity():
    files = sorted(p for p in HERE.glob("*.py") if not p.name.startswith("test_"))
    per_file = {p.name: sha256(p.read_bytes()) for p in files}
    aggregate = sha256("".join(f"{n} {h}\n" for n, h in per_file.items()).encode())
    git = {"commit": None, "generators_modified": None}
    try:
        def run(*args):
            return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True,
                                  check=True).stdout.strip()
        git["commit"] = run("rev-parse", "HEAD")
        git["generators_modified"] = bool(run("status", "--porcelain", "--untracked-files=all",
                                              "--", str(HERE.relative_to(ROOT))))
    except (OSError, subprocess.CalledProcessError):
        pass
    return {"files": per_file, "aggregate_sha256": aggregate, "git": git}


def write_atomic(path, data):
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(data)
    os.replace(tmp, path)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--preset", required=True)
    parser.add_argument("--config", required=True)
    parser.add_argument("--seed", required=True, type=int)
    parser.add_argument("--out-root", required=True)
    parser.add_argument("--range-policies", choices=sorted(ROLE_POLICIES), default="none")
    args = parser.parse_args(argv)
    run_dir = None
    try:
        preset_bytes = Path(args.preset).read_bytes()
        config_bytes = Path(args.config).read_bytes()
        preset_name = Path(args.preset).stem
        data, fields = build(load_yaml(args.preset, "preset"), load_yaml(args.config, "config"),
                             args.seed, preset_name, args.range_policies)
        now = datetime.datetime.now(datetime.timezone.utc)
        root = Path(args.out_root).resolve()
        root.mkdir(parents=True, exist_ok=True)
        run_dir = Path(tempfile.mkdtemp(
            prefix=f"{preset_name}-s{args.seed}-{now:%Y%m%dT%H%M%SZ}-", dir=root))
        # mkdtemp gives a private 0700 directory, like run_model.py's runs.
        write_atomic(run_dir / "trace", data)
        manifest = {
            "schema_version": 1,
            **fields,
            "trace": {"name": "trace", "sha256": sha256(data), "bytes": len(data)},
            "preset": {"path": args.preset, "sha256": sha256(preset_bytes)},
            "config": {"path": args.config, "sha256": sha256(config_bytes)},
            "generator_source": source_identity(),
            "python": platform.python_version(),
            "pyyaml": yaml.__version__,
            "argv": [sys.argv[0], *(argv if argv is not None else sys.argv[1:])],
            "utc_time": now.isoformat(timespec="seconds"),
        }
        write_atomic(run_dir / "manifest.json",
                     (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode())
    except (GenerationError, OSError) as e:
        if run_dir is not None:
            shutil.rmtree(run_dir, ignore_errors=True)
        print(f"generate: {e}", file=sys.stderr)
        return 1
    print(run_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
