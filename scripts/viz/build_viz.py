#!/usr/bin/env python3
"""Build the run viewer's bundle from one model run directory (`make viz`).

Reads the run's result.json and, when present, timeseries.csv and events.jsonl, in
the formats of docs/metrics.md ("Time series and event log"). It checks them against
that format and the run's configuration, then writes data.json and the page files
(index.html, viewer.js, viewer.css) into the output directory, which must lie outside
the run directory. The page replays the event log's entry changes itself.

Masks and presence vectors become lists of agent numbers and strings of '0'/'1' in
line order, because JavaScript numbers lose bits past 2^53 and its bit operators
work on 32 bits.
"""

import argparse
import csv
import json
from pathlib import Path
import shutil
import sys

PAGE_FILES = ("index.html", "viewer.js", "viewer.css")
EVENT_LOG_LIMIT = 50000  # the runner refuses an event log for longer traces

TIMESERIES_COLUMNS = (
    "window", "first_seq", "last_seq", "read_ops", "write_ops", "handoff_ops",
    "cache_data_misses", "cache_permission_misses",
    "directory_demand_lookups", "directory_release_lookups",
    "directory_line_probes", "directory_region_probes", "split_line_allocations",
    "line_directory_evictions", "region_directory_evictions", "probe_messages",
    "messages", "logical_bytes", "line_entries_live", "region_entries_live",
)
EVENT_KEYS = ("seq", "agent", "op", "address", "outcome", "miss_cause", "messages", "entries")
MESSAGE_KEYS = ("opcode", "source", "destination", "address", "scope", "cause",
                "payload_bytes", "transaction", "flags")
OPCODES = ("GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM", "ReleaseAck",
           "ProbeS", "ProbeI", "ProbeData", "ProbeDone", "FwdData", "Commit", "CommitAck",
           "MemRead", "MemWrite", "MemData", "MemAck", "ReadNC", "WriteNC", "DataNC", "AckNC")
CAUSES = ("coherence", "cache_replacement", "directory_replacement", "split_replacement",
          "software", "prefetch")
OPS = ("READ", "WRITE", "HANDOFF")
OUTCOMES = ("hit", "data_miss", "permission_miss", "none", "uncached")
STATES = ("U", "S", "M")
BYPASS_STATES = ("none", "granted", "revoked")
CONFIG_FIELDS = ("mode", "agent_count", "cpu_agents", "line_bytes", "region_lines",
                 "directory_line_entries", "directory_line_ways",
                 "directory_region_entries", "directory_region_ways",
                 "dual_pool_entries", "dual_pool_ways", "region_entry")


class BuildError(Exception):
    pass


def require(condition, where, message):
    if not condition:
        raise BuildError(f"{where}: {message}")


def is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def directory_tables(config):
    """Each active table's entries and ways, from the configuration (docs/configuration.md)."""
    mode = config["mode"]
    if mode == "line":
        names = ("line",)
    elif mode == "region":
        names = ("region",)
    elif mode == "dual":
        names = ("pool",) if config["dual_pool_entries"] > 0 else ("line", "region")
    else:
        names = ()
    fields = {"line": "directory_line", "region": "directory_region", "pool": "dual_pool"}
    return {name: {"entries": config[fields[name] + "_entries"], "ways": config[fields[name] + "_ways"]}
            for name in names}


def read_result(run_dir):
    path = run_dir / "result.json"
    require(path.is_file(), str(run_dir), "no result.json (a failed run writes failure.json instead)")
    result = json.loads(path.read_text())
    require(result.get("status") == "success", str(path), "status is not success")
    require(result.get("backend") == "model", str(path),
            "not a model result; the RTL writes no time series or event log")
    config = result.get("configuration")
    require(isinstance(config, dict), str(path), "no configuration object")
    for field in CONFIG_FIELDS:
        require(field in config, str(path), f"configuration has no {field} (an older result format?)")
    require(is_int(result.get("completed_records")), str(path), "no integer completed_records")
    return result


def read_timeseries(path):
    with path.open(newline="") as stream:
        rows = list(csv.reader(stream))
    require(rows and tuple(rows[0]) == TIMESERIES_COLUMNS, str(path),
            "header is not the docs/metrics.md column order: " + ",".join(rows[0] if rows else []))
    values = []
    next_seq = 0
    for number, row in enumerate(rows[1:], start=2):
        where = f"{path}:{number}"
        require(len(row) == len(TIMESERIES_COLUMNS), where, f"{len(row)} values, expected {len(TIMESERIES_COLUMNS)}")
        try:
            ints = [int(value) for value in row]
        except ValueError:
            raise BuildError(f"{where}: a value is not a decimal integer") from None
        require(ints[0] == number - 2, where, f"window {ints[0]}, expected {number - 2}")
        require(ints[1] == next_seq and ints[2] >= ints[1], where,
                f"window covers seq {ints[1]}..{ints[2]}, expected to start at {next_seq}")
        next_seq = ints[2] + 1
        values.append(ints)
    return {"columns": list(TIMESERIES_COLUMNS), "rows": values, "records": next_seq}


def agent_list(mask, agent_count, where):
    require(is_int(mask) and 0 <= mask < (1 << agent_count), where, f"mask {mask!r} is not an agent mask")
    return [agent for agent in range(agent_count) if mask >> agent & 1]


def convert_entry(entry, config, where):
    """Check one logged entry and turn its bit fields into lists and strings."""
    if entry is None:
        return None
    require(isinstance(entry, dict) and entry.get("type") in ("line", "region"), where,
            "entry is not null or an object with type line or region")
    require(is_int(entry.get("base")), where, "entry base is not an integer")
    agents = config["agent_count"]
    converted = dict(entry)
    if "lines" in entry:  # sectored region entry
        lines = entry["lines"]
        require(isinstance(lines, list) and len(lines) == config["region_lines"]
                and all(isinstance(line, dict) for line in lines), where,
                f"sectored entry needs {config['region_lines']} line objects")
        converted["lines"] = [dict(line, mask=agent_list(line.get("mask"), agents, where)) for line in lines]
    elif "presence" in entry:  # dual-mode region entry
        presence = entry["presence"]
        lines = config["region_lines"]
        require(is_int(presence) and 0 <= presence < (1 << lines), where, f"presence {presence!r} out of range")
        require(is_int(entry.get("owner")) and 0 <= entry["owner"] < agents, where, "owner is not an agent")
        require(entry.get("bypass") in BYPASS_STATES, where, f"bypass {entry.get('bypass')!r}")
        converted["presence"] = "".join("1" if presence >> line & 1 else "0" for line in range(lines))
    else:  # line entry or coarse region entry
        require(entry.get("state") in STATES, where, f"state {entry.get('state')!r}")
        converted["mask"] = agent_list(entry.get("mask"), agents, where)
    return converted


def read_events(path, config, tables):
    node_count = config["agent_count"] + 2  # agents, then the directory, then memory
    events = []
    with path.open() as stream:
        for number, line in enumerate(stream, start=1):
            where = f"{path}:{number}"
            try:
                event = json.loads(line)
            except json.JSONDecodeError as error:
                raise BuildError(f"{where}: not JSON ({error})") from None
            require(isinstance(event, dict) and tuple(event) == EVENT_KEYS, where,
                    "keys are not " + ", ".join(EVENT_KEYS) + " in that order")
            require(event["seq"] == number - 1, where, f"seq {event['seq']}, expected {number - 1}")
            require(is_int(event["agent"]) and 0 <= event["agent"] < config["agent_count"], where, "agent out of range")
            require(is_int(event["address"]), where, "address is not an integer")
            require(event["op"] in OPS, where, f"op {event['op']!r}")
            require(event["outcome"] in OUTCOMES, where, f"outcome {event['outcome']!r}")
            require(isinstance(event["messages"], list) and isinstance(event["entries"], list), where,
                    "messages and entries must be lists")
            for message in event["messages"]:
                require(isinstance(message, dict) and tuple(message) == MESSAGE_KEYS, where,
                        "message keys are not " + ", ".join(MESSAGE_KEYS) + " in that order")
                require(message["opcode"] in OPCODES, where, f"opcode {message['opcode']!r}")
                require(message["cause"] in CAUSES, where, f"cause {message['cause']!r}")
                require(message["scope"] in ("line", "region"), where, f"scope {message['scope']!r}")
                for end in ("source", "destination"):
                    require(is_int(message[end]) and 0 <= message[end] < node_count, where, f"{end} out of range")
                require(is_int(message["address"]), where, "message address is not an integer")
                # A WriteNC carries its record's 1 to 8 bytes.
                allowed = (1, 2, 4, 8) if message["opcode"] == "WriteNC" else (0, config["line_bytes"])
                require(message["payload_bytes"] in allowed, where,
                        f"payload_bytes {message['payload_bytes']!r} is not {' or '.join(map(str, allowed))}")
                transaction = message["transaction"]
                require(transaction is None or (isinstance(transaction, list) and len(transaction) == 2
                                                and all(is_int(v) for v in transaction)), where,
                        "transaction is not null or [requester, ID]")
                require(isinstance(message["flags"], list), where, "flags is not a list")
            entries = []
            for change in event["entries"]:
                require(isinstance(change, dict), where, "an entries item is not an object")
                table = change.get("table")
                require(table in tables, where, f"table {table!r} is not active in {config['mode']} mode")
                require(is_int(change.get("slot")) and 0 <= change["slot"] < tables[table]["entries"], where,
                        f"slot {change.get('slot')!r} outside the {table} table")
                entries.append({"table": table, "slot": change["slot"],
                                "entry": convert_entry(change.get("entry"), config, where)})
            event["entries"] = entries
            events.append(event)
    return events


def missing_reason(result, name, flag):
    """Why the run directory has no time series or event log, for the page."""
    provenance = result.get("provenance", {})
    if name == "events" and result["completed_records"] > EVENT_LOG_LIMIT:
        return (f"The trace has {result['completed_records']} records; the runner writes an event "
                f"log only for traces of at most {EVENT_LOG_LIMIT}.")
    if provenance.get(flag) in (0, False):
        return f"The run was made without {'--timeseries-every' if name == 'timeseries' else '--event-log'}."
    return f"The run directory has no {'timeseries.csv' if name == 'timeseries' else 'events.jsonl'}."


def build(run_dir, out_dir):
    run_dir = Path(run_dir).resolve()
    out_dir = Path(out_dir).resolve()
    require(out_dir != run_dir and run_dir not in out_dir.parents, str(out_dir),
            "the bundle must go outside the run directory")
    result = read_result(run_dir)
    config = result["configuration"]
    tables = directory_tables(config)
    records = result["completed_records"]

    timeseries = None
    if (run_dir / "timeseries.csv").is_file():
        timeseries = read_timeseries(run_dir / "timeseries.csv")
        require(timeseries["records"] == records, str(run_dir / "timeseries.csv"),
                f"windows cover {timeseries['records']} records, the result has {records}")
    events = None
    if (run_dir / "events.jsonl").is_file():
        events = read_events(run_dir / "events.jsonl", config, tables)
        require(len(events) == records, str(run_dir / "events.jsonl"),
                f"{len(events)} lines, the result has {records} records")

    cpus = config["cpu_agents"]
    data = {
        "run": {"name": result.get("provenance", {}).get("run_id", run_dir.name),
                "path": str(run_dir), "mode": config["mode"], "completed_records": records,
                "configuration": config, "trace_generator": result.get("provenance", {}).get("trace_generator")},
        "agents": [{"id": agent, "kind": "cpu" if agent < cpus else "accelerator"}
                   for agent in range(config["agent_count"])],
        "directory_node": config["agent_count"],
        "memory_node": config["agent_count"] + 1,
        "tables": tables,
        "timeseries": timeseries,
        "events": events,
        "missing": {"timeseries": None if timeseries else missing_reason(result, "timeseries", "timeseries_every"),
                    "events": None if events is not None else missing_reason(result, "events", "event_log")},
    }
    out_dir.mkdir(parents=True, exist_ok=True)
    page_dir = Path(__file__).resolve().parent
    for name in PAGE_FILES:
        shutil.copyfile(page_dir / name, out_dir / name)
    (out_dir / "data.json").write_text(json.dumps(data, separators=(",", ":")) + "\n")
    return data


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("run_dir", help="a model run directory holding result.json")
    parser.add_argument("--out", required=True, help="bundle directory, outside the run directory")
    args = parser.parse_args(argv)
    try:
        data = build(args.run_dir, args.out)
    except (BuildError, OSError, json.JSONDecodeError) as error:
        print(f"build_viz: {error}", file=sys.stderr)
        return 1
    views = ["time series" if data["timeseries"] else None, "event log" if data["events"] is not None else None]
    print(f"build_viz: {args.out}/data.json ({', '.join(v for v in views if v) or 'summary only'})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
