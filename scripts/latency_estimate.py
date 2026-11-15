#!/usr/bin/env python3
"""Modeled latency estimate from model result counters (never written to result.json).

usage: latency_estimate.py --coefficients FILE.yml [--out FILE.md] RESULT.json [RESULT.json ...]

Reads each result's diagnostics_v4 counters and a coefficient file (see
configs/experiments/latency-coefficients.yml) and prints a Markdown report: the
modeled cycles per component for every result at the base coefficients, then a
sweep that varies one coefficient at a time over its listed values.

The estimate is additive: every message and memory access costs its coefficient
and all of them are sequential. That is close for this machine, which runs one
trace operation at a time, but hardware could overlap probes to several
sharers, so these numbers overstate such a system. They are "modeled", not
RTL cycles, and are kept out of the result files.

A software-mode result also gets the software maintenance cost C of
docs/metrics.md as its own component; its flushes' memory traffic is already
in the message and memory components.
"""

import argparse
import json
from pathlib import Path
import sys

import yaml

LINKS = ("cache_to_directory", "directory_to_cache", "cache_to_cache",
         "directory_to_memory", "memory_to_directory")
COEFFICIENTS = ("cache_hit_cycles", "directory_lookup_cycles",
                *(f"{link}_message_cycles" for link in LINKS),
                "payload_cycles_per_byte", "memory_read_cycles", "memory_write_cycles",
                "software_handoff_cycles", "software_flush_cycles", "software_invalidate_cycles")
ASSUMPTION = ("Modeled latency, additive: each message and memory access costs its coefficient "
              "and all of them are sequential. Probes to several sharers could overlap in "
              "hardware, so a real system could be faster. Coefficients are assumptions, not "
              "measurements; these are not RTL cycles.")


def load_coefficients(path):
    """Return {name: {"value", "sweep", "note"}} after checking the file has exactly the names used."""
    data = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    if not isinstance(data, dict) or not isinstance(data.get("coefficients"), dict):
        raise ValueError(f"{path}: expected a 'coefficients' mapping")
    table = data["coefficients"]
    if set(table) != set(COEFFICIENTS):
        raise ValueError(f"{path}: coefficients must be exactly {list(COEFFICIENTS)}")
    for name, entry in table.items():
        numbers = [entry.get("value"), *entry.get("sweep", [])]
        if (set(entry) != {"value", "sweep", "note"} or not entry["sweep"]
                or any(type(n) not in (int, float) or n < 0 for n in numbers)):
            raise ValueError(f"{path}: {name} needs a nonnegative value, a nonempty sweep, and a note")
    return table


def load_result(path):
    result = json.loads(Path(path).read_text(encoding="utf-8"))
    if result.get("measurement_scope") != "diagnostics_v4":
        raise ValueError(f"{path}: needs measurement_scope diagnostics_v4, got "
                         f"{result.get('measurement_scope')!r}")
    return result


def components(result, values):
    """Cycles per component for one result; `values` maps coefficient name to number."""
    counters = result["counters"]
    link = counters["traffic_by_link"]
    cycles = {
        "cache hits": values["cache_hit_cycles"] * (
            counters["cache_read_hits"] + counters["cache_write_hits"]),
        "directory lookups": values["directory_lookup_cycles"] * (
            counters["directory_demand_lookups"] + counters["directory_release_lookups"]),
    }
    for name in LINKS:
        cycles[f"{name} messages"] = values[f"{name}_message_cycles"] * link[name]["messages"]
    cycles["payload bytes"] = values["payload_cycles_per_byte"] * sum(
        link[name]["payload_bytes"] for name in LINKS)
    cycles["memory reads"] = values["memory_read_cycles"] * counters["memory_line_reads"]
    cycles["memory writes"] = values["memory_write_cycles"] * counters["memory_line_writes"]
    # C = handoff_ops * c_handoff + software_flush_lines * c_flush
    #   + invalidated_lines.software * c_invalidate; HANDOFF costs nothing in hardware modes.
    cycles["software maintenance (C)"] = 0
    if result["configuration"]["mode"] == "software":
        cycles["software maintenance (C)"] = (
            values["software_handoff_cycles"] * counters["handoff_ops"]
            + values["software_flush_cycles"] * counters["dirty_writeback_lines"]["software"]
            + values["software_invalidate_cycles"] * counters["invalidated_lines"]["software"])
    return cycles


def operations(counters):
    return counters["read_ops"] + counters["write_ops"]


def estimate(result, values):
    """Return (total cycles, cycles per READ/WRITE operation) for one result."""
    total = sum(components(result, values).values())
    ops = operations(result["counters"])
    return total, (total / ops if ops else None)


def number(value):
    return "" if value is None else f"{value:.4g}"


def label(path, result):
    configuration = result["configuration"]
    return f"{Path(path).parent.name} ({configuration['mode']})"


def report(coefficients, results):
    """`results` is a list of (label, result). Return the Markdown report."""
    base = {name: entry["value"] for name, entry in coefficients.items()}
    names = [name for name, _ in results]
    head = "| " + " | ".join(["", *names]) + " |\n|" + " --- |" * (len(names) + 1)
    text = ["# Modeled latency estimate", "", ASSUMPTION, "",
            "Cycles are totals over the trace; per-operation figures divide by READ and WRITE "
            "records. Software maintenance (C: handoffs, flushes, invalidations) is costed only "
            "for software-mode results; their memory traffic is in the message and memory rows.", "",
            "## Base coefficients", "",
            "| coefficient | value | note |", "| --- | --- | --- |"]
    text += [f"| {n} | {e['value']} | {e['note']} |" for n, e in coefficients.items()]
    breakdown = [components(r, base) for _, r in results]
    text += ["", "## Modeled cycles by component (base coefficients)", "", head]
    for component in breakdown[0]:
        text.append("| " + " | ".join([component, *(number(b[component]) for b in breakdown)]) + " |")
    totals = [estimate(r, base) for _, r in results]
    text.append("| **total modeled cycles** | " + " | ".join(number(t[0]) for t in totals) + " |")
    text.append("| **modeled cycles per READ/WRITE** | " + " | ".join(number(t[1]) for t in totals) + " |")
    text += ["", "## Sweep: modeled cycles per READ/WRITE, one coefficient varied at a time", "",
             "Other coefficients stay at their base values.", "",
             "| coefficient | value | " + " | ".join(names) + " |",
             "|" + " --- |" * (len(names) + 2)]
    for name, entry in coefficients.items():
        for value in entry["sweep"]:
            row = [number(estimate(r, dict(base, **{name: value}))[1]) for _, r in results]
            text.append("| " + " | ".join([name, str(value), *row]) + " |")
    return "\n".join(text) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--coefficients", required=True)
    parser.add_argument("--out")
    parser.add_argument("results", nargs="+")
    args = parser.parse_args(argv)
    try:
        coefficients = load_coefficients(args.coefficients)
        results = [(label(p, r), r) for p, r in ((p, load_result(p)) for p in args.results)]
    except (OSError, ValueError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    text = report(coefficients, results)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
