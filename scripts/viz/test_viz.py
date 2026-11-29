#!/usr/bin/env python3
"""Tests for the run viewer: the data builder, the server, and the page logic.

Inputs are small hand-made run directories in the docs/metrics.md formats. The page
tests run viewer.js through page_check.js under gjs, and skip when gjs is not
installed; no browser is started.
"""

import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.request

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import build_viz  # noqa: E402

CONFIG = {
    "mode": "dual", "memory_bytes": 65536, "line_bytes": 64, "region_lines": 4,
    "agent_count": 2, "cpu_agents": 1, "cpu_cache_lines": 8, "accel_cache_lines": 8,
    "cache_ways": 8, "directory_line_entries": 4, "directory_line_ways": 2,
    "directory_region_entries": 2, "directory_region_ways": 2, "replacement": "round_robin",
    "read_grant": "shared", "dirty_transfer": "memory", "upgrade_grant": "data",
    "clean_eviction": "notify", "owner_bypass_entries": 0, "owner_bypass_ways": 1,
    "region_entry": "coarse", "dual_merge": "none", "dual_pool_entries": 0, "dual_pool_ways": 1,
    "region_fill": "none", "bypass_resync": "none", "bypass_filter_bits": 0,
    "split_filter_bits": 0, "split_filter_period": 1, "filter_hashes": 2,
    "hidden_filter_buckets": 0, "hidden_filter_counter_bits": 4, "seed": 0,
}
DIRECTORY = 2  # agents 0 and 1, then the directory, then memory
MEMORY = 3


def message(opcode, source, destination, address, cause="coherence", payload=0, flags=()):
    return {"opcode": opcode, "source": source, "destination": destination, "address": address,
            "scope": "line", "cause": cause, "payload_bytes": payload, "transaction": [source, 0],
            "flags": list(flags)}


# Agent 0 (CPU) reads line 0x40 and gets a region entry; agent 1 (accelerator) writes
# line 0x40, which splits it into a line entry; agent 0's HANDOFF clears the line entry.
EVENTS = [
    {"seq": 0, "agent": 0, "op": "READ", "address": 0x40, "outcome": "data_miss", "miss_cause": "cold",
     "messages": [message("GetS", 0, DIRECTORY, 0x40), message("MemRead", DIRECTORY, MEMORY, 0x40),
                  message("MemData", MEMORY, DIRECTORY, 0x40, payload=64),
                  message("GrantS", DIRECTORY, 0, 0x40, payload=64), message("Commit", 0, DIRECTORY, 0x40)],
     "entries": [{"table": "region", "slot": 1,
                  "entry": {"type": "region", "base": 0, "owner": 0, "presence": 0b0010, "bypass": "none"}}]},
    {"seq": 1, "agent": 1, "op": "WRITE", "address": 0x44, "outcome": "data_miss", "miss_cause": "coherence",
     "messages": [message("GetM", 1, DIRECTORY, 0x40), message("ProbeI", DIRECTORY, 0, 0x40, flags=["revoke"]),
                  message("ProbeDone", 0, DIRECTORY, 0x40)],
     "entries": [{"table": "line", "slot": 3, "entry": {"type": "line", "base": 0x40, "state": "M", "mask": 0b10}}]},
    {"seq": 2, "agent": 0, "op": "HANDOFF", "address": 0x40, "outcome": "none", "miss_cause": None,
     "messages": [], "entries": [{"table": "line", "slot": 3, "entry": None}]},
]
TIMESERIES = [list(build_viz.TIMESERIES_COLUMNS),
              [0, 0, 1, 1, 1, 0, 2, 0, 2, 0, 1, 1, 1, 0, 0, 1, 8, 200, 1, 1],
              [1, 2, 2, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1]]


def write_run(run_dir, events=True, records=3, config=None, timeseries=None):
    run_dir.mkdir(parents=True)
    result = {"schema_version": 1, "status": "success", "backend": "model", "mode": "dual",
              "completed_records": records, "configuration": config or CONFIG,
              "provenance": {"run_id": run_dir.name, "timeseries_every": 2, "event_log": events,
                             "trace_generator": "unspecified"}}
    (run_dir / "result.json").write_text(json.dumps(result))
    rows = timeseries or TIMESERIES
    (run_dir / "timeseries.csv").write_text("\n".join(",".join(str(v) for v in row) for row in rows) + "\n")
    if events:
        (run_dir / "events.jsonl").write_text("".join(json.dumps(e) + "\n" for e in EVENTS))


class BuildTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.run_dir = self.tmp / "run"
        self.out = self.tmp / "viz"

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def test_bundle_with_event_log(self):
        write_run(self.run_dir)
        data = build_viz.build(self.run_dir, self.out)
        for name in build_viz.PAGE_FILES + ("data.json",):
            self.assertTrue((self.out / name).is_file(), name)
        self.assertEqual(json.loads((self.out / "data.json").read_text()), json.loads(json.dumps(data)))
        self.assertEqual([a["kind"] for a in data["agents"]], ["cpu", "accelerator"])
        self.assertEqual((data["directory_node"], data["memory_node"]), (DIRECTORY, MEMORY))
        self.assertEqual(data["tables"], {"line": {"entries": 4, "ways": 2}, "region": {"entries": 2, "ways": 2}})
        self.assertEqual(len(data["timeseries"]["rows"]), 2)
        # Bit fields become agent lists and line-order strings.
        self.assertEqual(data["events"][0]["entries"][0]["entry"]["presence"], "0100")
        self.assertEqual(data["events"][1]["entries"][0]["entry"]["mask"], [1])
        self.assertIsNone(data["events"][2]["entries"][0]["entry"])
        self.assertEqual(data["missing"], {"timeseries": None, "events": None})

    def test_bundle_without_event_log(self):
        write_run(self.run_dir, events=False)
        data = build_viz.build(self.run_dir, self.out)
        self.assertIsNone(data["events"])
        self.assertIn("--event-log", data["missing"]["events"])

    def test_large_trace_reason(self):
        row = [0, 0, 59999] + [0] * 17
        write_run(self.run_dir, events=False, records=60000, timeseries=[TIMESERIES[0], row])
        data = build_viz.build(self.run_dir, self.out)
        self.assertIn("50000", data["missing"]["events"])

    def test_pool_and_sectored_tables(self):
        self.assertEqual(build_viz.directory_tables(dict(CONFIG, dual_pool_entries=8, dual_pool_ways=4)),
                         {"pool": {"entries": 8, "ways": 4}})
        self.assertEqual(build_viz.directory_tables(dict(CONFIG, mode="software")), {})
        sectored = {"type": "region", "base": 0, "lines": [{"mask": 1, "m": 0}, {"mask": 3, "m": 0},
                                                            {"mask": 0, "m": 0}, {"mask": 2, "m": 1}]}
        converted = build_viz.convert_entry(sectored, dict(CONFIG, mode="region"), "test")
        self.assertEqual([line["mask"] for line in converted["lines"]], [[0], [0, 1], [], [1]])

    def assert_fails(self, text):
        with self.assertRaises(build_viz.BuildError) as raised:
            build_viz.build(self.run_dir, self.out)
        self.assertIn(text, str(raised.exception))

    def test_rejects_wrong_column_order(self):
        header = list(build_viz.TIMESERIES_COLUMNS)
        header[3], header[4] = header[4], header[3]
        write_run(self.run_dir, timeseries=[header] + TIMESERIES[1:])
        self.assert_fails("column order")

    def test_rejects_slot_outside_table(self):
        write_run(self.run_dir)
        events = [dict(e) for e in EVENTS]
        events[1]["entries"] = [dict(events[1]["entries"][0], slot=4)]
        (self.run_dir / "events.jsonl").write_text("".join(json.dumps(e) + "\n" for e in events))
        self.assert_fails("outside the line table")

    def test_rejects_bad_message_fields(self):
        for field, value, text in (("address", "0x40", "message address"),
                                   ("transaction", [0], "transaction"),
                                   ("payload_bytes", 32, "payload_bytes")):
            with self.subTest(field=field):
                shutil.rmtree(self.run_dir, ignore_errors=True)
                write_run(self.run_dir)
                events = json.loads(json.dumps(EVENTS))
                events[0]["messages"][0][field] = value
                (self.run_dir / "events.jsonl").write_text("".join(json.dumps(e) + "\n" for e in events))
                self.assert_fails(text)

    def test_rejects_inactive_table(self):
        write_run(self.run_dir, config=dict(CONFIG, mode="line"))
        self.assert_fails("not active in line mode")

    def test_rejects_old_result(self):
        old = {k: v for k, v in CONFIG.items() if k != "agent_count"}
        write_run(self.run_dir, config=old)
        self.assert_fails("no agent_count")

    def test_rejects_bundle_inside_run(self):
        write_run(self.run_dir)
        self.out = self.run_dir / "viz"
        self.assert_fails("outside the run directory")


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


class ServeTest(unittest.TestCase):
    """The `make viz-serve` command: Python's http.server bound to 127.0.0.1."""

    def test_serves_page_and_data(self):
        tmp = Path(tempfile.mkdtemp())
        try:
            write_run(tmp / "run")
            build_viz.build(tmp / "run", tmp / "viz")
            port = free_port()
            server = subprocess.Popen([sys.executable, "-m", "http.server", str(port), "--bind", "127.0.0.1",
                                       "--directory", str(tmp / "viz")],
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                base = f"http://127.0.0.1:{port}/"
                deadline = time.monotonic() + 10
                while True:
                    try:
                        page = urllib.request.urlopen(base, timeout=2).read().decode()
                        break
                    except OSError:
                        if time.monotonic() > deadline:
                            raise
                        time.sleep(0.1)
                self.assertIn('<script src="viewer.js">', page)
                data = json.loads(urllib.request.urlopen(base + "data.json", timeout=2).read())
                self.assertEqual(len(data["events"]), 3)
                self.assertIn(b"function directoryAfter", urllib.request.urlopen(base + "viewer.js", timeout=2).read())
            finally:
                server.kill()
                server.wait(timeout=10)
            with self.assertRaises(OSError):
                urllib.request.urlopen(base, timeout=2)
        finally:
            shutil.rmtree(tmp)


@unittest.skipUnless(shutil.which("gjs"), "gjs (a JavaScript runtime) is not installed")
class PageTest(unittest.TestCase):
    def run_page(self, events):
        tmp = Path(tempfile.mkdtemp())
        try:
            write_run(tmp / "run", events=events)
            build_viz.build(tmp / "run", tmp / "viz")
            process = subprocess.run(["gjs", str(HERE / "page_check.js"), str(tmp / "viz")],
                                     capture_output=True, text=True, timeout=60)
            self.assertEqual(process.returncode, 0, process.stderr)
            return json.loads(process.stdout)
        finally:
            shutil.rmtree(tmp)

    def test_replay_and_views(self):
        out = self.run_page(events=True)
        # Directory after each record, from an empty directory.
        self.assertEqual([[slot for slot, _ in s["region"]] for s in out["states"]], [[1], [1], [1]])
        self.assertEqual([[slot for slot, _ in s["line"]] for s in out["states"]], [[], [3], []])
        self.assertEqual(out["states"][1]["line"][0][1]["state"], "M")
        self.assertEqual([view["messages"] for view in out["views"]], [5, 3, 1])  # the last is the "no messages" line
        self.assertIn("CPU 0", out["views"][0]["record"])
        self.assertIn("window 1", out["views"][2]["position"])
        self.assertIn("0100", out["views"][0]["tables"])
        self.assertIn("Invalidated in this record: slot 3", out["views"][2]["tables"])
        self.assertEqual(out["afterStep"], [0, 1])
        self.assertEqual(out["beforeLast"], [0, 3])
        self.assertEqual(out["pastLast"], [1, 0])  # past record 0's last message: record 1's first
        self.assertEqual(out["notes"], [None, None, None])
        self.assertEqual(out["charts"], 5)
        # Slider to 1; play from 0 and one tick; pause; right, left; a click at the
        # right edge of a chart goes to the last window's first record, seq 2.
        self.assertEqual(out["controls"], {"slider": 1, "playing": ["Pause", True], "afterTick": 1,
                                           "paused": ["Play", True], "afterRight": 2, "afterLeft": 1,
                                           "chartClickLast": 2})

    def test_time_series_only(self):
        out = self.run_page(events=False)
        self.assertEqual(out["length"], 2)  # the slider steps over windows
        self.assertIn("window 1 of 1 (records 2 to 2)", out["views"][1]["position"])
        self.assertIsNone(out["notes"][0])
        self.assertIn("--event-log", out["notes"][1])
        self.assertIn("--event-log", out["notes"][2])
        self.assertEqual(out["controls"], {"slider": 1, "playing": ["Pause", True], "afterTick": 1,
                                           "paused": ["Play", True], "afterRight": 1, "afterLeft": 0,
                                           "chartClickLast": 1})


if __name__ == "__main__":
    unittest.main()
