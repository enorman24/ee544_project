#!/usr/bin/env python3
"""CACTI estimate of directory-table area and energy from model results.

usage: cacti_estimate.py [--cacti-dir DIR] [--tech-nm N] [--updates-per-search X]
                         [--clock-ghz F] [--coefficients FILE.yml]
                         [--out FILE.md] RESULT.json [RESULT.json ...]

Each active directory table of a result's configuration becomes one CACTI 7
array (build it with `make cacti`). The script prints a Markdown report with
area, read and write energy per access, and leakage power for every table,
and the directory energy of the run (docs/metrics.md, "Area and energy
estimate"): per table, dynamic energy = searches * read energy + updates *
write energy, from the model's table-search counters, and leakage energy =
leakage power * the modeled trace time, which is latency_estimate.py's total
at the base coefficients over an assumed clock. The two are reported apart.
RTL results have no table-search counters, so they are refused.

CACTI has no tag-only directory array. A table is modeled as a CACTI cache of
its entries whose tag width is T' (docs/metrics.md) and whose data block is
the entry's other bits rounded up to whole bytes, with the table's ways, or
CACTI's fully associative option when the table has one set. Every report says
so. Numbers are a "CACTI estimate", not synthesized area.

Each result also gets area_ratio_to_line_x1: its total area over CACTI's area for
line mode's table at budget factor 1 of the same configuration, one entry per
cached line rounded down to whole sets; 0 for software and broadcast results.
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
import latency_estimate  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CACTI_DIR = ROOT / "build/tools/cacti"
COEFFICIENTS = latency_estimate.COEFFICIENTS_FILE
PROBE_COUNTERS = {"line": ("directory_line_probes",), "region": ("directory_region_probes",),
                  "pool": ("directory_line_probes", "directory_region_probes")}
# CACTI 7 reads these technology files; other nodes are interpolated between them.
NATIVE_NODES_NM = (22, 32, 45, 65, 90, 180)
APPROXIMATION = (
    "CACTI estimate, not synthesized area. CACTI has no tag-only directory array, so each "
    "directory table is modeled as a CACTI cache: tag width T' from the storage formula, a "
    "data block of the entry's other bits rounded up to whole bytes, the table's ways "
    "(fully associative when it has one set). CACTI's own tag and data overheads are included "
    "and are not removed. Single bank, 360 K, itrs-hp cells, CACTI's default optimization "
    "target. Searches per table are the model's table searches (demand + release + internal); "
    "the shared pool is one array whose searches are both counters', each one read. Updates are "
    "assumed, not counted: see the updates-per-search setting. Leakage energy is leakage power "
    "times the modeled trace time, so it depends on the latency coefficients and the assumed "
    "clock, and is reported apart from dynamic energy. Agent-side tables (owner bypass tables, "
    "a region buffer, probe filters) are outside the directory energy.")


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
                            if "error" in line.lower() or "must" in line), f"exit status {process.returncode}")
            raise RuntimeError(f"CACTI failed: {message.strip()}")
        rows = list(csv.reader(outfile.read_text(encoding="utf-8").splitlines()))
    names = [n.strip() for n in rows[0]]
    return dict(zip(names, (v.strip() for v in rows[-1])))


def searches(table, model_only):
    """Searches of one table: its table-search counters, the three classes summed."""
    return sum(sum(model_only[name].values()) for name in PROBE_COUNTERS[table["name"]])


def estimate_table(table, row, model_only, updates_per_search, modeled_ns):
    count = searches(table, model_only)
    updates = updates_per_search * count
    read, write = float(row["Dynamic read energy (nJ)"]), float(row["Dynamic write energy (nJ)"])
    leakage_mw = float(row["Standby leakage per bank(mW)"])
    return {
        "area_mm2": float(row["Area (mm2)"]), "read_nj": read, "write_nj": write,
        "search_nj": None if row["Dynamic search energy (nJ)"] == "N/A"
        else float(row["Dynamic search energy (nJ)"]),
        "leakage_mw": leakage_mw, "searches": count, "updates": updates,
        "dynamic_nj": count * read + updates * write,
        "leakage_nj": leakage_mw * modeled_ns * 1e-3,  # mW * ns = pJ
    }


def num(value):
    return "" if value is None else f"{value:.4g}"


def report(entries, tech_nm, updates_per_search, clock_ghz):
    """`entries`: per result, (label, configuration, run, tables with estimates or errors, and
    line mode's table at budget factor 1 with its area or error); run holds the modeled cycles
    and nanoseconds and the READ and WRITE records."""
    text = ["# CACTI estimate of directory-table area and energy", "", APPROXIMATION, "",
            f"Technology {tech_nm} nm: CACTI 7 "
            + ("has a native file for this node." if tech_nm in NATIVE_NODES_NM else
               f"has no native file for this node and interpolates (native: {NATIVE_NODES_NM})."),
            f"Updates per search: {updates_per_search} (assumed). "
            "Dynamic energy = searches * read energy + updates * write energy.",
            f"Leakage energy = leakage power * modeled trace time: the modeled latency total at "
            f"the base coefficients over an assumed {clock_ghz} GHz clock.", ""]
    heads = ["table", "entries", "ways", "sets", "tag bits T'", "block bytes", "area mm2",
             "read nJ", "write nJ", "search nJ", "leakage mW", "searches", "updates", "dynamic nJ",
             "leakage nJ"]
    for label, configuration, run, tables, reference in entries:
        text += [f"## {label}", "",
                 f"Mode {configuration['mode']}; tracking_bits {compare_modes.tracking_bits(configuration)}.", ""]
        if not tables:
            text += [f"{configuration['mode'].capitalize()} mode has no directory tables; area_ratio_to_line_x1 0.",
                     ""]
            continue
        text += ["| " + " | ".join(heads) + " |", "|" + " --- |" * len(heads)]
        totals = {"area_mm2": 0.0, "leakage_mw": 0.0, "dynamic_nj": 0.0, "leakage_nj": 0.0}
        for table, block, estimate in tables:
            fixed = [table["name"], table["entries"], table["ways"], table["sets"],
                     table["tag_bits"], block]
            if isinstance(estimate, str):
                text.append("| " + " | ".join(map(str, fixed)) + f" | {estimate} |" + " |" * 8)
                continue
            for key in totals:
                totals[key] += estimate[key]
            cells = [num(estimate[k]) for k in ("area_mm2", "read_nj", "write_nj", "search_nj",
                                                "leakage_mw")]
            cells += [estimate["searches"], num(estimate["updates"]), num(estimate["dynamic_nj"]),
                      num(estimate["leakage_nj"])]
            text.append("| " + " | ".join(map(str, fixed + cells)) + " |")
        if any(isinstance(e, str) for _, _, e in tables):
            text.append("")
            continue
        text.append(f"| **total** | | | | | | {num(totals['area_mm2'])} | | | | "
                    f"{num(totals['leakage_mw'])} | | | {num(totals['dynamic_nj'])} | "
                    f"{num(totals['leakage_nj'])} |")
        line, area = reference
        text += ["", f"area_ratio_to_line_x1 "
                 + (f"{num(totals['area_mm2'] / area)}: total area over line mode's table at budget factor 1 "
                    f"({line['entries']} entries, {line['ways']} ways, {num(area)} mm2)." if not isinstance(area, str)
                    else f"blank: line mode's table at budget factor 1 ({line['entries']} entries): {area}.")]
        records = run["records"]
        per_1000 = (lambda nj: num(1000 * nj / records)) if records else (lambda nj: "")
        total_nj = totals["dynamic_nj"] + totals["leakage_nj"]
        text += ["", f"Modeled trace time {num(run['cycles'])} cycles, {num(run['ns'])} ns. "
                 f"{records} READ and WRITE records.", "",
                 "| directory energy | nJ | nJ per 1,000 READ and WRITE |", "| --- | --- | --- |",
                 f"| dynamic | {num(totals['dynamic_nj'])} | {per_1000(totals['dynamic_nj'])} |",
                 f"| leakage | {num(totals['leakage_nj'])} | {per_1000(totals['leakage_nj'])} |",
                 f"| total | {num(total_nj)} | {per_1000(total_nj)} |", ""]
    return "\n".join(text)


def line_x1_table(configuration):
    """Line mode's table at budget factor 1 of `configuration` (docs/metrics.md, Area and energy
    estimate): one entry per cached line, rounded down to whole sets of the line ways, or any
    whole number when the configuration's line table is fully associative."""
    entries = compare_modes.budget_line_entries(configuration, 1)
    ways = configuration["directory_line_ways"]
    if ways == configuration["directory_line_entries"]:
        ways = entries
    config = dict(configuration, mode="line", directory_line_entries=entries, directory_line_ways=ways)
    return compare_modes.directory_tables(config)[0]


def cacti_row(table, cacti_dir, template, tech_nm, cache):
    config_text, block = cacti_config(template, table, tech_nm)
    if config_text not in cache:
        cache[config_text] = run_cacti(cacti_dir, config_text, table["name"])
    return cache[config_text], block


def estimate_result(path, cacti_dir, template, tech_nm, updates_per_search, clock_ghz, base, cache):
    result = latency_estimate.load_result(path)
    configuration = result["configuration"]
    # One array holding three modes' tables in turn is an assumption with no layout to price
    # (decision 0025 row 8). A result saved before mode switching has no such field.
    if configuration.get("mode_switch_window", 0) > 0:
        raise ValueError(f"{path}: mode_switch_window above 0: a mode switching run has no one table layout "
                         "for CACTI to model")
    tables = []
    if configuration["mode"] in ("software", "broadcast"):  # No directory, so nothing for CACTI to model.
        return f"{Path(path).parent.name} ({configuration['mode']})", configuration, None, tables, None
    cycles = latency_estimate.estimate(result, base)[0]
    run = {"cycles": cycles, "ns": cycles / clock_ghz,
           "records": latency_estimate.operations(result["counters"])}
    model_only = result.get("model_only_counters", {})
    if not all(name in model_only for name in PROBE_COUNTERS["pool"]):
        raise ValueError(f"{path}: no table-search counters (directory_line_probes, "
                         "directory_region_probes); RTL results do not have them")
    for table in compare_modes.directory_tables(configuration):
        block = cacti_config(template, table, tech_nm)[1]
        try:
            estimate = estimate_table(table, cacti_row(table, cacti_dir, template, tech_nm, cache)[0], model_only,
                                      updates_per_search, run["ns"])
        except RuntimeError as error:
            estimate = str(error)
        tables.append((table, block, estimate))
    reference = line_x1_table(configuration)
    try:
        reference_area = float(cacti_row(reference, cacti_dir, template, tech_nm, cache)[0]["Area (mm2)"])
    except RuntimeError as error:
        reference_area = str(error)
    return (f"{Path(path).parent.name} ({configuration['mode']})", configuration, run, tables,
            (reference, reference_area))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cacti-dir", default=str(CACTI_DIR))
    parser.add_argument("--tech-nm", type=int, default=22)
    parser.add_argument("--updates-per-search", type=float, default=1.0)
    parser.add_argument("--clock-ghz", type=float, default=1.0)
    parser.add_argument("--coefficients", default=str(COEFFICIENTS),
                        help="latency coefficients whose base values give the modeled trace time")
    parser.add_argument("--out")
    parser.add_argument("results", nargs="+")
    args = parser.parse_args(argv)
    if args.clock_ghz <= 0:
        print("error: --clock-ghz must be positive", file=sys.stderr)
        return 1
    cacti_dir = Path(args.cacti_dir).resolve()
    if not (cacti_dir / "cacti").is_file():
        print(f"error: no CACTI at {cacti_dir}/cacti; run `make cacti`", file=sys.stderr)
        return 1
    template = (cacti_dir / "cache.cfg").read_text(encoding="utf-8")
    cache = {}
    try:
        base = {name: entry["value"]
                for name, entry in latency_estimate.load_coefficients(args.coefficients).items()}
        entries = [estimate_result(p, cacti_dir, template, args.tech_nm, args.updates_per_search,
                                   args.clock_ghz, base, cache)
                   for p in args.results]
    except (OSError, ValueError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    text = report(entries, args.tech_nm, args.updates_per_search, args.clock_ghz)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 1 if any(isinstance(e, str) for *_, tables, _ in entries for _, _, e in tables) else 0


if __name__ == "__main__":
    sys.exit(main())
