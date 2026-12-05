#!/usr/bin/env python3
"""Modeled latency estimate from model result counters (never written to result.json).

usage: latency_estimate.py --coefficients FILE.yml [--out FILE.md] RESULT.json [RESULT.json ...]
       latency_estimate.py --coefficients FILE.yml --raw-csv RAW.csv [--out FILE.csv]

Reads each result's diagnostics_v4 counters and a coefficient file (see
configs/experiments/latency-coefficients.yml) and prints a Markdown report: the
modeled cycles per component for every result at the base coefficients, then a
sweep that varies one coefficient at a time over its listed values.

With --raw-csv it runs the same cost model on every row of a compare_modes.py
raw.csv, which holds every counter it reads, and prints a CSV: per run, the
modeled cycles and cycles per READ/WRITE at the base coefficients, the least and
greatest per-operation value over the sweep (base included), and the directory
busyness, the share of the modeled time spent in directory lookups, with its
sweep range. Busyness is modeled and serial, not contention: this machine runs
one operation at a time, so nothing queues at the directory. It then gives the
cycles per READ/WRITE with the accelerator link cost of the coefficient file's
accelerator_link mapping, which the sweep never reads: a message crossing the
link to an accelerator costs k local messages (the model-only accelerator link
counters), and each back-invalidation of an accelerator s more crossing messages.
One column per link_factor point, and one at k = 4 with the largest surcharge
point; blank for a row saved before the counters.

The estimate is additive: every message and memory access costs its coefficient
and all of them are sequential. That is close for this machine, which runs one
trace operation at a time, but hardware could overlap probes to several
sharers, so these numbers overstate such a system. They are "modeled", not
RTL cycles, and are kept out of the result files.

A software-mode result also gets the software maintenance cost C of
docs/metrics.md as its own component; its flushes' memory traffic is already
in the message and memory components. So does a range_policy: trace result,
over its software ranges: c_handoff for each HANDOFF that covers one.

A miss that skips the directory (owner bypass, region buffer) is priced by the
same components: it has no lookup and no cache-directory messages, only its
memory messages. The report gives bypassed_misses and the price of one such
miss beside the totals, and self_invalidated_lines, which cost nothing. A region fill's `prefetch` traffic is in the additive
total; the report also gives the total with the fill fully overlapped, which
still charges the read of each filled line never used.
"""

import argparse
import csv
import io
import json
from pathlib import Path
import sys

import yaml

ROOT = Path(__file__).resolve().parents[1]
COEFFICIENTS_FILE = ROOT / "configs/experiments/latency-coefficients.yml"
# Configuration modes, and compare_modes.py modes, whose runs pay the software cost C.
SOFTWARE_MODES = ("software", "software_uncached", "software_mixed")
# The compare_modes.py modes with range_policy: trace, which pay C over their software ranges only.
RANGE_MODES = ("line_ranges", "region_ranges", "dual_ranges")
# The raw.csv columns that name a run in the --raw-csv output.
RUN_COLUMNS = ("workload", "seed", "mode", "read_grant", "budget", "region_lines")
# raw.csv columns that hold text even where it looks like a number (a budget label "2").
RAW_TEXT_COLUMNS = {"workload", "pattern", "preset_sha256", "mode", "read_grant", "budget", "backend",
                    "trace_sha256", "result_path"}
LINKS = ("cache_to_directory", "directory_to_cache", "cache_to_cache",
         "directory_to_memory", "memory_to_directory")
COEFFICIENTS = ("cache_hit_cycles", "directory_lookup_cycles",
                *(f"{link}_message_cycles" for link in LINKS),
                "payload_cycles_per_byte", "memory_read_cycles", "memory_write_cycles",
                "software_handoff_cycles", "software_flush_cycles", "software_invalidate_cycles")
# The accelerator link cost's two entries (the coefficient file's accelerator_link mapping),
# the requester roles of its counters, and the link factor of the comparison's decider row.
LINK_COST = ("link_factor", "eviction_surcharge")
ROLES = ("cpu", "accelerator")
DECIDER_LINK_FACTOR = 4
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


def load_link_cost(path):
    """Return the accelerator_link mapping, {name: {"value", "points", "note"}}, after checking it."""
    data = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    table = data.get("accelerator_link") if isinstance(data, dict) else None
    if not isinstance(table, dict) or set(table) != set(LINK_COST):
        raise ValueError(f"{path}: expected an 'accelerator_link' mapping of exactly {list(LINK_COST)}")
    for name, entry in table.items():
        numbers = [entry.get("value"), *entry.get("points", [])]
        if (set(entry) != {"value", "points", "note"} or not entry["points"]
                or any(type(n) is not int or n < 0 for n in numbers)):
            raise ValueError(f"{path}: {name} needs a nonnegative integer value, nonempty points, and a note")
    if DECIDER_LINK_FACTOR not in table["link_factor"]["points"]:
        raise ValueError(f"{path}: link_factor points must include {DECIDER_LINK_FACTOR}, the decider's")
    return table


def link_settings(link_cost):
    """(k, s) of each --raw-csv link column: each link_factor point with the surcharge at its value,
    then the decider's k with the largest surcharge point."""
    surcharge = link_cost["eviction_surcharge"]
    return ([(k, surcharge["value"]) for k in link_cost["link_factor"]["points"]]
            + [(DECIDER_LINK_FACTOR, max(surcharge["points"]))])


def link_column(k, s):
    return f"modeled_cycles_per_op_link_k{k}" + (f"_s{s}" if s else "")


def link_cycles_per_op(row, values, k, s):
    """Modeled cycles per READ/WRITE of a raw.csv row with the accelerator link cost (docs/metrics.md,
    Latency and software maintenance), summed over both roles: each crossing costs k local messages
    and its payload k times, and each back-invalidation adds s crossing directory_to_cache messages.
    None for a row with no READ or WRITE records, or saved before the accelerator link counters."""
    ops = row["read_ops"] + row["write_ops"]
    if not ops or row.get("accelerator_back_invalidations.cpu", "") == "":
        return None
    extra = 0
    for role in ROLES:
        for name in LINKS:
            crossed = f"accelerator_link.{role}.{name}."
            extra += (k - 1) * (values[f"{name}_message_cycles"] * row[crossed + "messages"]
                                + values["payload_cycles_per_byte"] * row[crossed + "payload_bytes"])
        extra += s * k * values["directory_to_cache_message_cycles"] * row[f"accelerator_back_invalidations.{role}"]
    return (sum(counter_components(row, row["mode"], values).values()) + extra) / ops


def load_result(path):
    result = json.loads(Path(path).read_text(encoding="utf-8"))
    if result.get("measurement_scope") != "diagnostics_v4":
        raise ValueError(f"{path}: needs measurement_scope diagnostics_v4, got "
                         f"{result.get('measurement_scope')!r}")
    return result


def flatten_counters(counters, prefix=""):
    """Counter names with nested objects joined by dots, e.g. traffic_by_link.cache_to_directory.messages,
    as raw.csv names them."""
    flat = {}
    for name, value in counters.items():
        if isinstance(value, dict):
            flat.update(flatten_counters(value, f"{prefix}{name}."))
        else:
            flat[f"{prefix}{name}"] = value
    return flat


def counter_components(counters, mode, values):
    """Cycles per component from flat counter names (a raw.csv row, or a result's flattened
    counters) and the run's mode; `values` maps coefficient name to number."""
    cycles = {
        "cache hits": values["cache_hit_cycles"] * (counters["cache_read_hits"] + counters["cache_write_hits"]),
        "directory lookups": values["directory_lookup_cycles"] * (
            counters["directory_demand_lookups"] + counters["directory_release_lookups"]),
    }
    for name in LINKS:
        cycles[f"{name} messages"] = (values[f"{name}_message_cycles"]
                                      * counters[f"traffic_by_link.{name}.messages"])
    cycles["payload bytes"] = values["payload_cycles_per_byte"] * sum(
        counters[f"traffic_by_link.{name}.payload_bytes"] for name in LINKS)
    cycles["memory reads"] = values["memory_read_cycles"] * counters["memory_line_reads"]
    cycles["memory writes"] = values["memory_write_cycles"] * counters["memory_line_writes"]
    # C = handoff_ops * c_handoff + software_flush_lines * c_flush
    #   + invalidated_lines.software * c_invalidate; HANDOFF costs nothing in hardware modes.
    # A range-policy row pays c_handoff only for the HANDOFFs that cover a software range:
    # one over hardware lines alone needs no maintenance (docs/metrics.md).
    cycles["software maintenance (C)"] = 0
    if mode in SOFTWARE_MODES or mode in RANGE_MODES:
        handoffs = (counters["handoff_ops"] if mode in SOFTWARE_MODES
                    else counters["by_declared_policy.software_handoff_ops"])
        cycles["software maintenance (C)"] = (
            values["software_handoff_cycles"] * handoffs
            + values["software_flush_cycles"] * counters["dirty_writeback_lines.software"]
            + values["software_invalidate_cycles"] * counters["invalidated_lines.software"])
    return cycles


def components(result, values):
    """Cycles per component for one result; `values` maps coefficient name to number. A
    range_policy: trace result is costed as its compare_modes.py mode, <mode>_ranges."""
    config = result["configuration"]
    counters = flatten_counters(result["counters"])
    mode = config["mode"]
    if config.get("range_policy") == "trace":
        mode += "_ranges"
        counters["by_declared_policy.software_handoff_ops"] = (
            result["model_only_counters"]["by_declared_policy"]["software_handoff_ops"])
    return counter_components(counters, mode, values)


def sweep_settings(coefficients):
    """The base values, then each sweep value of each coefficient with the others at base."""
    base = {name: entry["value"] for name, entry in coefficients.items()}
    return [base] + [dict(base, **{name: value}) for name, entry in coefficients.items() for value in entry["sweep"]]


def row_estimate(row, settings):
    """Modeled cycles of one raw.csv row at each of `settings` (sweep_settings' list, base first).

    Returns the per-operation cycles and the directory busy share at each setting, in the
    same order, and the base total. A row with no READ or WRITE records has no
    per-operation value; a row with no lookups (software, broadcast) is never busy.
    """
    ops = row["read_ops"] + row["write_ops"]
    breakdowns = [counter_components(row, row["mode"], values) for values in settings]
    totals = [sum(cycles.values()) for cycles in breakdowns]
    return {"modeled_cycles": totals[0], "per_op": [total / ops if ops else None for total in totals],
            "busy": [cycles["directory lookups"] / total if cycles["directory lookups"] else 0
                     for cycles, total in zip(breakdowns, totals)]}


def raw_csv_report(coefficients, link_cost, rows):
    """One CSV row per raw.csv row: modeled cycles and directory busyness, base and sweep range,
    then modeled cycles per READ/WRITE at each accelerator link setting (base coefficients)."""
    settings = sweep_settings(coefficients)
    out = []
    for row in rows:
        estimate = row_estimate(row, settings)
        per_op = [v for v in estimate["per_op"] if v is not None]
        out.append({**{c: row.get(c, "") for c in RUN_COLUMNS},
                    "modeled_cycles": estimate["modeled_cycles"],
                    "modeled_cycles_per_op": estimate["per_op"][0],
                    "modeled_cycles_per_op_sweep_min": min(per_op, default=None),
                    "modeled_cycles_per_op_sweep_max": max(per_op, default=None),
                    "directory_busy_share": estimate["busy"][0],
                    "directory_busy_share_sweep_min": min(estimate["busy"]),
                    "directory_busy_share_sweep_max": max(estimate["busy"]),
                    **{link_column(k, s): link_cycles_per_op(row, settings[0], k, s)
                       for k, s in link_settings(link_cost)}})
    return out


def raw_value(column, text):
    """A raw.csv cell back as compare_modes.py wrote it: blank stays blank, then booleans, integers,
    floats."""
    if column in RAW_TEXT_COLUMNS or text == "":
        return text
    if text in ("True", "False"):
        return text == "True"
    for kind in (int, float):
        try:
            return kind(text)
        except ValueError:
            pass
    return text


def read_raw_csv(path):
    with open(path, newline="", encoding="utf-8") as handle:
        return [{c: raw_value(c, t) for c, t in row.items()} for row in csv.DictReader(handle)]


def operations(counters):
    return counters["read_ops"] + counters["write_ops"]


def estimate(result, values):
    """Return (total cycles, cycles per READ/WRITE operation) for one result."""
    total = sum(components(result, values).values())
    ops = operations(result["counters"])
    return total, (total / ops if ops else None)


def memory_fetch_cycles(result, values):
    """Price of one line read from memory without the directory: a miss that skips it,
    or one filled line. Its MemRead and MemData crossings, the memory read and one
    line of payload."""
    return (values["directory_to_memory_message_cycles"] + values["memory_read_cycles"]
            + values["memory_to_directory_message_cycles"]
            + result["configuration"]["line_bytes"] * values["payload_cycles_per_byte"])


def bypassed_misses(result):
    """None for an RTL result, which has no model_only_counters."""
    model_only = result.get("model_only_counters")
    return None if model_only is None else model_only["bypass"]["bypassed_misses"]


def self_invalidated_lines(result):
    """None for an RTL result, or a result saved before the untracked accelerator counters."""
    return result.get("model_only_counters", {}).get("self_invalidated_lines")


def overlapped_fill_total(result, values):
    """Total modeled cycles as if the region fill overlapped other work entirely.

    Removes the `prefetch` messages, payload and memory reads (one per prefetch
    MemRead), then adds back the read of each filled line never used. None for a
    result whose traffic has no `prefetch` cause.
    """
    opcodes = result["counters"]["traffic_by_opcode"]
    if "prefetch" not in opcodes["MemRead"]:
        return None
    total = estimate(result, values)[0]
    stray = [op for op, causes in opcodes.items()
             if op not in ("MemRead", "MemData") and causes["prefetch"]["messages"]]
    if stray:
        raise ValueError(f"prefetch messages outside MemRead and MemData: {stray}")
    reads = opcodes["MemRead"]["prefetch"]["messages"]
    if not reads and not opcodes["MemData"]["prefetch"]["messages"]:
        return total
    fill = (values["directory_to_memory_message_cycles"] * reads
            + values["memory_to_directory_message_cycles"] * opcodes["MemData"]["prefetch"]["messages"]
            + values["payload_cycles_per_byte"] * sum(c["prefetch"]["payload_bytes"] for c in opcodes.values())
            + values["memory_read_cycles"] * reads)
    unused = result["model_only_counters"]["unused_prefetched_lines"]
    return total - fill + unused * memory_fetch_cycles(result, values)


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
            "for software-mode results and the software ranges of range_policy: trace results; "
            "their memory traffic is in the message and memory rows.", "",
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
    text.append("| total with the region fill overlapped | "
                + " | ".join(number(overlapped_fill_total(r, base)) for _, r in results) + " |")
    misses = [bypassed_misses(r) for _, r in results]
    text.append("| bypassed misses (skip the directory) | "
                + " | ".join("" if n is None else str(n) for n in misses) + " |")
    text.append("| modeled cycles of one bypassed miss | "
                + " | ".join(number(memory_fetch_cycles(r, base)) for _, r in results) + " |")
    dropped = [self_invalidated_lines(r) for _, r in results]
    text.append("| self-invalidated lines (no cost) | "
                + " | ".join("" if n is None else str(n) for n in dropped) + " |")
    text += ["", "A bypassed miss makes no directory lookup and sends no cache-directory message; "
             "its MemRead and MemData are in the memory link rows, so one costs "
             "directory_to_memory + memory_read + memory_to_directory + line_bytes * payload cycles. "
             "The overlapped-fill total removes the region fill's `prefetch` messages and memory "
             "reads, as if the fill ran off the demand's critical path, but keeps the read of each "
             "filled line never used; it is blank for results without the `prefetch` cause, and "
             "the bypassed-miss count is blank for RTL results. A self-invalidating accelerator's "
             "HANDOFF drops its lines at no modeled cost; their count is blank for RTL results and "
             "results saved before the counter."]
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
    parser.add_argument("--raw-csv", help="estimate every run of this compare_modes.py raw.csv instead")
    parser.add_argument("results", nargs="*")
    args = parser.parse_args(argv)
    if bool(args.raw_csv) == bool(args.results):
        parser.error("give RESULT.json files or --raw-csv, not both")
    try:
        coefficients = load_coefficients(args.coefficients)
        if args.raw_csv:
            rows = raw_csv_report(coefficients, load_link_cost(args.coefficients), read_raw_csv(args.raw_csv))
            buffer = io.StringIO()
            writer = csv.DictWriter(buffer, list(rows[0]) if rows else list(RUN_COLUMNS), lineterminator="\n")
            writer.writeheader()
            writer.writerows({k: "" if v is None else f"{v:.6g}" if isinstance(v, float) else v
                              for k, v in row.items()} for row in rows)
            text = buffer.getvalue()
        else:
            results = [(label(p, r), r) for p, r in ((p, load_result(p)) for p in args.results)]
            text = report(coefficients, results)
    except (OSError, ValueError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
