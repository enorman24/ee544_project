#!/usr/bin/env python3
"""Lines covered by every HANDOFF of a trace, for software_baseline.py's --handoff-lines.

usage: handoff_lines.py --out FILE.csv [--trace TRACE ...] [--repo DIR] [--presets DIR]
                        [--work-root DIR] [--real-trace-root DIR] [--jobs N] [RAW.csv ...]

Writes one row per trace: trace_sha256, handoff_records and handoff_lines_covered, the sum
over its HANDOFF records of size / line_bytes (a HANDOFF's range is whole lines; ranges
that overlap are counted once per HANDOFF, as a software scan walks each one).

--trace reads a trace file; its line size comes from the manifest.json beside it.

A RAW.csv is a compare_modes.py result. For each trace its software,
software_uncached and software_mixed rows replayed, the trace is made again: a synthetic one with the
generator of --repo (default this checkout) from the preset named by the row's workload
(in --presets, default the repo's workloads/generators/presets), the base_config of the
experiment.yml beside the raw.csv, and the row's seed; a real one is read from --real-trace-root/<workload>/trace. The preset's and the trace's SHA-256 must
match the row's preset_sha256 and trace_sha256, and the HANDOFF count its handoff_ops, or
nothing is written. Generated traces go under --work-root and are deleted once counted.
Hardware rows are skipped: they pay no scan.
"""

import argparse
import concurrent.futures
import csv
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

import yaml

ROOT = Path(__file__).resolve().parents[1]
SOFTWARE_MODES = ("software", "software_uncached", "software_mixed")


def count_handoffs(trace, line_bytes):
    """(SHA-256 of the exact bytes, HANDOFF records, lines they cover)."""
    digest = hashlib.sha256()
    records = lines = 0
    with open(trace, "rb") as handle:
        for text in handle:
            digest.update(text)
            fields = text.split()
            # A record has seven fields; the header, POLICY declarations and comments do not.
            if len(fields) == 7 and fields[2] == b"HANDOFF":
                size = int(fields[4])
                if size % line_bytes:
                    raise ValueError(f"{trace}: HANDOFF size {size} is not whole {line_bytes}-byte lines")
                records += 1
                lines += size // line_bytes
    return digest.hexdigest(), records, lines


def file_sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def software_traces(raw_csv):
    """{trace_sha256: what makes it again} for the software rows of one raw.csv."""
    raw_csv = Path(raw_csv)
    experiment = yaml.safe_load((raw_csv.parent / "experiment.yml").read_text(encoding="utf-8"))
    traces = {}
    with open(raw_csv, newline="", encoding="utf-8") as handle:
        for row in csv.DictReader(handle):
            if row["mode"] not in SOFTWARE_MODES:
                continue
            source = {"workload": row["workload"], "seed": row["seed"], "synthetic": row["synthetic"] == "True",
                      "preset_sha256": row["preset_sha256"], "base_config": experiment["base_config"],
                      "handoff_ops": int(row["handoff_ops"]), "raw_csv": str(raw_csv)}
            known = traces.setdefault(row["trace_sha256"], source)
            if known["handoff_ops"] != source["handoff_ops"]:
                raise ValueError(f"{raw_csv}: trace {row['trace_sha256']} has rows with different handoff_ops")
    return traces


def made_again(sha, source, repo, presets, work_root, real_root):
    """(sha, records, lines) of the trace a raw.csv row replayed, checked against the row."""
    where = f"{source['raw_csv']}: {source['workload']} seed {source['seed']}"
    if not source["synthetic"]:
        directory = real_root / source["workload"]
        manifest = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
        found = count_handoffs(directory / "trace", manifest["geometry"]["line_bytes"])
    else:
        preset = presets / f"{source['workload']}.yml"
        if file_sha256(preset) != source["preset_sha256"]:
            raise ValueError(f"{where}: {preset} differs from the preset the row was made with")
        config = repo / source["base_config"]
        line_bytes = yaml.safe_load(config.read_text(encoding="utf-8"))["line_bytes"]
        out = subprocess.run(
            [sys.executable, str(repo / "workloads/generators/generate.py"), "--preset", str(preset),
             "--config", str(config), "--seed", source["seed"], "--out-root", str(work_root)],
            capture_output=True, text=True)
        if out.returncode != 0:
            raise ValueError(f"{where}: generating failed: {out.stderr.strip()}")
        trace_dir = Path(out.stdout.strip())
        try:
            found = count_handoffs(trace_dir / "trace", line_bytes)
        finally:
            shutil.rmtree(trace_dir)
    if found[0] != sha:
        raise ValueError(f"{where}: the trace made again has SHA-256 {found[0]}, the row {sha}")
    if found[1] != source["handoff_ops"]:
        raise ValueError(f"{where}: {found[1]} HANDOFF records, the row's handoff_ops is {source['handoff_ops']}")
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", required=True)
    parser.add_argument("--trace", action="append", default=[], help="a trace file with manifest.json beside it")
    parser.add_argument("--repo", default=str(ROOT), help="tree whose generator, presets and configs make the traces")
    parser.add_argument("--presets", help="preset directory (default the repo's workloads/generators/presets)")
    parser.add_argument("--work-root", default="runs/handoff-lines")
    parser.add_argument("--real-trace-root", default="runs/real")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("raw_csv", nargs="*")
    args = parser.parse_args(argv)
    if not args.trace and not args.raw_csv:
        parser.error("give --trace or a raw.csv")
    work_root, real_root = Path(args.work_root), Path(args.real_trace_root)
    repo = Path(args.repo)
    presets = Path(args.presets) if args.presets else repo / "workloads/generators/presets"
    try:
        found = []
        for trace in args.trace:
            manifest = json.loads((Path(trace).parent / "manifest.json").read_text(encoding="utf-8"))
            found.append(count_handoffs(trace, manifest["geometry"]["line_bytes"]))
        sources = {}
        for raw_csv in args.raw_csv:
            for sha, source in software_traces(raw_csv).items():
                sources.setdefault(sha, source)
        work_root.mkdir(parents=True, exist_ok=True)

        def checked(item):
            # Every trace is tried, so one run names every mismatch, not only the first.
            try:
                return made_again(*item, repo, presets, work_root, real_root)
            except (OSError, ValueError, KeyError) as error:
                return error

        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            results = list(pool.map(checked, sorted(sources.items())))
        errors = [str(result) for result in results if isinstance(result, Exception)]
        if errors:
            raise ValueError("\n".join(errors))
        found += results
    except (OSError, ValueError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    rows = {sha: (records, lines) for sha, records, lines in found}
    with open(args.out, "w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow(["trace_sha256", "handoff_records", "handoff_lines_covered"])
        writer.writerows([sha, *rows[sha]] for sha in sorted(rows))
    print(f"{len(rows)} traces: {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
