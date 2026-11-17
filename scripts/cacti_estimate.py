#!/usr/bin/env python3
"""CACTI estimate of directory-table area and energy from model results.

usage: cacti_estimate.py [--cacti-dir DIR] [--tech-nm N] [--updates-per-lookup X]
                         [--out FILE.md] RESULT.json [RESULT.json ...]

Each active directory table of a result's configuration becomes one CACTI 7
array (build it with `make cacti`). The script prints a Markdown report with
area, read and write energy per access, and leakage for every table, and a
dynamic energy per table from the result's counters:
lookups * read energy + updates * write energy.

CACTI has no tag-only directory array. A table is modeled as a CACTI cache of
its entries whose tag width is T' (docs/metrics.md) and whose data block is
the entry's other bits rounded up to whole bytes, with the table's ways, or
CACTI's fully associative option when the table has one set. Every report says
so. Numbers are a "CACTI estimate", not synthesized area.
"""

import argparse
import csv
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))

import compare_modes  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CACTI_DIR = ROOT / "build/tools/cacti"
# CACTI 7 reads these technology files; other nodes are interpolated between them.
NATIVE_NODES_NM = (22, 32, 45, 65, 90, 180)
APPROXIMATION = (
    "CACTI estimate, not synthesized area. CACTI has no tag-only directory array, so each "
    "directory table is modeled as a CACTI cache: tag width T' from the storage formula, a "
    "data block of the entry's other bits rounded up to whole bytes, the table's ways "
    "(fully associative when it has one set). CACTI's own tag and data overheads are included "
    "and are not removed. Single bank, 360 K, itrs-hp cells, CACTI's default optimization "
    "target. Updates are assumed, not counted: see the updates-per-lookup setting. Lookups per "
    "table are demand + release lookups, which for the region table of dual mode is an upper "
    "bound (dual searches it only when no line entry tracks the target).")


def substitute(template, key, value):
    """Replace the value on the one line of `template` that starts with `key`."""
    lines = template.splitlines()
    hits = [i for i, line in enumerate(lines) if line.startswith(key)]
    if len(hits) != 1:
        raise ValueError(f"CACTI template: expected one line starting {key!r}, found {len(hits)}")
    lines[hits[0]] = f"{key} {value}"
    return "\n".join(lines) + "\n"


def cacti_config(template, table, tech_nm):
    """CACTI input text for one directory table."""
    block = math.ceil(table["other_bits"] / 8)
    fully_associative = table["sets"] == 1
    text = template
    for key, value in (
            ("-size (bytes)", table["entries"] * block),
            ("-block size (bytes)", block),
            ("-associativity", 0 if fully_associative else table["ways"]),
            ("-technology (u)", f"{tech_nm / 1000:.3f}"),
            ("-output/input bus width", block * 8),
            ("-tag size (b)", table["tag_bits"])):
        text = substitute(text, key, value)
    if fully_associative:  # CACTI needs a search port to model a fully associative array
        text = substitute(text, "-single ended read ports", "0") + "-search port 1\n"
    return text, block


def run_cacti(cacti_dir, text, tag):
    """Run CACTI on `text`; return its output row as a dict, or raise RuntimeError."""
    with tempfile.TemporaryDirectory(prefix="dgc-cacti-") as scratch:
        infile = Path(scratch) / f"{tag}.cfg"
        infile.write_text(text, encoding="utf-8")
        # CACTI reads tech_params/ relative to its working directory.
        process = subprocess.run([str(Path(cacti_dir) / "cacti"), "-infile", str(infile)],
                                 cwd=cacti_dir, capture_output=True, text=True, timeout=300)
        outfile = Path(f"{infile}.out")
        if process.returncode != 0 or not outfile.is_file():
            message = next((line for line in (process.stdout + process.stderr).splitlines()
                            if "rror" in line or "must" in line), f"exit status {process.returncode}")
            raise RuntimeError(f"CACTI failed: {message.strip()}")
        rows = list(csv.reader(outfile.read_text(encoding="utf-8").splitlines()))
    names = [n.strip() for n in rows[0]]
    return dict(zip(names, (v.strip() for v in rows[-1])))


def lookups(table, counters):
    """Tag searches of one table: demand + release lookups.

    This is exact for line and region mode. Dual mode searches its
    region table only when no line entry tracks the target, so there it is an
    upper bound for the region table. The dual pool is one array whose demand
    reads two sets (the line's and the region's); this counts one lookup each.
    """
    return counters["directory_demand_lookups"] + counters["directory_release_lookups"]


def estimate_table(table, row, counters, updates_per_lookup):
    count = lookups(table, counters)
    updates = updates_per_lookup * count
    read, write = float(row["Dynamic read energy (nJ)"]), float(row["Dynamic write energy (nJ)"])
    return {
        "area_mm2": float(row["Area (mm2)"]), "read_nj": read, "write_nj": write,
        "search_nj": None if row["Dynamic search energy (nJ)"] == "N/A"
        else float(row["Dynamic search energy (nJ)"]),
        "leakage_mw": float(row["Standby leakage per bank(mW)"]),
        "lookups": count, "updates": updates, "dynamic_nj": count * read + updates * write,
    }


def num(value):
    return "" if value is None else f"{value:.4g}"


def report(entries, tech_nm, updates_per_lookup):
    """`entries`: per result, (label, configuration, tables with estimates or errors)."""
    text = ["# CACTI estimate of directory-table area and energy", "", APPROXIMATION, "",
            f"Technology {tech_nm} nm: CACTI 7 "
            + ("has a native file for this node." if tech_nm in NATIVE_NODES_NM else
               f"has no native file for this node and interpolates (native: {NATIVE_NODES_NM})."),
            f"Updates per lookup: {updates_per_lookup} (assumed). "
            "Dynamic energy = lookups * read energy + updates * write energy.", ""]
    heads = ["table", "entries", "ways", "sets", "tag bits T'", "block bytes", "area mm2",
             "read nJ", "write nJ", "search nJ", "leakage mW", "lookups", "updates", "dynamic nJ"]
    for label, configuration, tables in entries:
        text += [f"## {label}", "",
                 f"Mode {configuration['mode']}; tracking_bits {compare_modes.tracking_bits(configuration)}.", ""]
        if not tables:
            text += ["Software mode has no directory tables.", ""]
            continue
        text += ["| " + " | ".join(heads) + " |", "|" + " --- |" * len(heads)]
        totals = {"area_mm2": 0.0, "leakage_mw": 0.0, "dynamic_nj": 0.0}
        for table, block, estimate in tables:
            fixed = [table["name"], table["entries"], table["ways"], table["sets"],
                     table["tag_bits"], block]
            if isinstance(estimate, str):
                text.append("| " + " | ".join(map(str, fixed)) + f" | {estimate} |" + " |" * 7)
                continue
            for key in totals:
                totals[key] += estimate[key]
            cells = [num(estimate[k]) for k in ("area_mm2", "read_nj", "write_nj", "search_nj",
                                                "leakage_mw")]
            cells += [estimate["lookups"], num(estimate["updates"]), num(estimate["dynamic_nj"])]
            text.append("| " + " | ".join(map(str, fixed + cells)) + " |")
        if all(not isinstance(e, str) for _, _, e in tables):
            text.append(f"| **total** | | | | | | {num(totals['area_mm2'])} | | | | "
                        f"{num(totals['leakage_mw'])} | | | {num(totals['dynamic_nj'])} |")
        text.append("")
    return "\n".join(text)


def estimate_result(path, cacti_dir, template, tech_nm, updates_per_lookup, cache):
    result = json.loads(Path(path).read_text(encoding="utf-8"))
    configuration, counters = result["configuration"], result["counters"]
    tables = []
    if configuration["mode"] == "software":  # No directory, so nothing for CACTI to model.
        return f"{Path(path).parent.name} (software)", configuration, tables
    for table in compare_modes.directory_tables(configuration):
        config_text, block = cacti_config(template, table, tech_nm)
        try:
            if config_text not in cache:
                cache[config_text] = run_cacti(cacti_dir, config_text, table["name"])
            estimate = estimate_table(table, cache[config_text], counters, updates_per_lookup)
        except RuntimeError as error:
            estimate = str(error)
        tables.append((table, block, estimate))
    return f"{Path(path).parent.name} ({configuration['mode']})", configuration, tables


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cacti-dir", default=str(CACTI_DIR))
    parser.add_argument("--tech-nm", type=int, default=22)
    parser.add_argument("--updates-per-lookup", type=float, default=1.0)
    parser.add_argument("--out")
    parser.add_argument("results", nargs="+")
    args = parser.parse_args(argv)
    cacti_dir = Path(args.cacti_dir).resolve()
    if not (cacti_dir / "cacti").is_file():
        print(f"error: no CACTI at {cacti_dir}/cacti; run `make cacti`", file=sys.stderr)
        return 1
    template = (cacti_dir / "cache.cfg").read_text(encoding="utf-8")
    cache = {}
    try:
        entries = [estimate_result(p, cacti_dir, template, args.tech_nm, args.updates_per_lookup, cache)
                   for p in args.results]
    except (OSError, ValueError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    text = report(entries, args.tech_nm, args.updates_per_lookup)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 1 if any(isinstance(e, str) for _, _, tables in entries for _, _, e in tables) else 0


if __name__ == "__main__":
    sys.exit(main())
