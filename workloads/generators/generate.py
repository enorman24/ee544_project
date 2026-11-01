#!/usr/bin/env python3
"""Generate a synthetic trace v1 file plus manifest.json from a preset.

usage: generate.py --preset FILE.yml --config RUN.yml --seed N --out-root DIR

The preset (full YAML, Python-only) names the pattern and every parameter; no
defaults are hidden. From the flat run configuration only line_bytes,
memory_bytes and agent_count are read; the trace never depends on mode or
capacity fields. PyYAML is more lenient than the flat-subset C++ parser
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

import bulk_shared
import gemm
import handoff
import llm_decode
from dgtrace import GenerationError, Layout, Rng, TraceBuilder, is_pow2

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PATTERNS = {"handoff": handoff, "bulk_shared": bulk_shared, "gemm": gemm,
            "llm_decode": llm_decode}
COMMON = ("pattern", "max_records", "buffer_align")
VALUE_STREAM = 0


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
    for key in ("line_bytes", "memory_bytes", "agent_count"):
        if not is_int(config.get(key)):
            raise GenerationError(f"configuration {key} must be an integer")
        geo[key] = config[key]
    if geo["agent_count"] != 2:
        raise GenerationError("generators assume agent_count 2 (CPU 0, accelerator 1)")
    if not is_pow2(geo["line_bytes"]) or geo["line_bytes"] < 8:
        raise GenerationError("configuration line_bytes must be a power of two >= 8")
    if not is_pow2(geo["memory_bytes"]) or geo["memory_bytes"] > 1 << 32:
        raise GenerationError("configuration memory_bytes must be a power of two <= 2^32")
    return geo


def build(preset, config, seed, preset_name):
    """Return (trace bytes, manifest fields) without touching the filesystem."""
    if not is_int(seed) or not 0 <= seed < 1 << 32:
        raise GenerationError("seed must be an integer in 0..2^32-1")
    module = check_preset(preset)
    geo = geometry(config)
    params = {k: preset[k] for k in module.PARAMS}
    b = TraceBuilder(geo["line_bytes"], geo["memory_bytes"], geo["agent_count"],
                     preset["max_records"], Rng.stream(seed, VALUE_STREAM))
    layout = Layout(geo["memory_bytes"], preset["buffer_align"])
    module.generate(b, layout, params, seed)
    pattern = preset["pattern"]
    # The preset file name stays out of the trace bytes (it is in the
    # manifest), so a renamed copy of a preset yields the same trace.
    data = b.render([
        f"Synthetic {pattern} workload; not an application execution.",
        f"generator {pattern} v{module.VERSION}, seed {seed}; provenance in manifest.json.",
    ])
    fields = {
        "pattern": pattern,
        "generator_version": module.VERSION,
        "synthetic": True,
        "description": module.DESCRIPTION,
        "preset_name": preset_name,
        "parameters": {k: preset[k] for k in COMMON[1:]} | params,
        "seed": seed,
        "geometry": geo,
        "buffers": layout.buffers,
        "record_counts": dict(b.counts),
        "records": len(b.records),
    }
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
    args = parser.parse_args(argv)
    run_dir = None
    try:
        preset_bytes = Path(args.preset).read_bytes()
        config_bytes = Path(args.config).read_bytes()
        preset_name = Path(args.preset).stem
        data, fields = build(load_yaml(args.preset, "preset"), load_yaml(args.config, "config"),
                             args.seed, preset_name)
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
