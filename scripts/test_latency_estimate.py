#!/usr/bin/env python3
"""Tests for latency_estimate.py on small hand-built results (no model run)."""

import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import latency_estimate as le  # noqa: E402

COEFFICIENTS = ROOT / "configs/experiments/latency-coefficients.yml"


def link(messages, payload_bytes):
    return {"messages": messages, "control_bytes": 10 * messages, "payload_bytes": payload_bytes,
            "logical_bytes": 10 * messages + payload_bytes}


OPCODES = ("GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM", "ReleaseAck", "ProbeS",
           "ProbeI", "ProbeData", "ProbeDone", "FwdData", "Commit", "CommitAck", "MemRead", "MemWrite",
           "MemData", "MemAck")
CAUSES = ("coherence", "cache_replacement", "directory_replacement", "split_replacement", "software",
          "prefetch")


def result(scope="diagnostics_v4"):
    # traffic_by_opcode holds only the prefetch entries the tests set; the estimate
    # reads no other cause from it.
    counters = {
        "read_ops": 10, "write_ops": 10, "cache_read_hits": 3, "cache_write_hits": 1,
        "directory_demand_lookups": 12, "directory_release_lookups": 4,
        "memory_line_reads": 5, "memory_line_writes": 2,
        "traffic_by_opcode": {op: {cause: link(0, 0) for cause in CAUSES} for op in OPCODES},
        "traffic_by_link": {
            "cache_to_directory": link(12, 64), "directory_to_cache": link(12, 128),
            "cache_to_cache": link(0, 0), "directory_to_memory": link(7, 128),
            "memory_to_directory": link(5, 320)},
    }
    return {"measurement_scope": scope, "configuration": {"mode": "line", "line_bytes": 64},
            "counters": counters,
            "model_only_counters": {"bypass": {"bypassed_misses": 0}, "unused_prefetched_lines": 0}}


def add_memory_read(counters, cause):
    """One more line read from memory without the directory: MemRead, MemData, a memory read."""
    counters["memory_line_reads"] += 1
    counters["traffic_by_link"]["directory_to_memory"]["messages"] += 1
    counters["traffic_by_link"]["memory_to_directory"]["messages"] += 1
    counters["traffic_by_link"]["memory_to_directory"]["payload_bytes"] += 64
    counters["traffic_by_opcode"]["MemRead"][cause]["messages"] += 1
    counters["traffic_by_opcode"]["MemData"][cause]["messages"] += 1
    counters["traffic_by_opcode"]["MemData"][cause]["payload_bytes"] += 64


class EstimateTest(unittest.TestCase):
    def setUp(self):
        self.coefficients = le.load_coefficients(COEFFICIENTS)
        self.base = {name: entry["value"] for name, entry in self.coefficients.items()}

    def test_components_by_hand(self):
        # Base coefficients: hit 4, lookup 10, every message 10, 0.125 per payload byte,
        # memory read 100 and write 100.
        cycles = le.components(result(), self.base)
        self.assertEqual(cycles["cache hits"], 4 * 4)
        self.assertEqual(cycles["directory lookups"], 10 * 16)
        self.assertEqual(sum(cycles[f"{name} messages"] for name in le.LINKS), 10 * 36)
        self.assertEqual(cycles["payload bytes"], 0.125 * (64 + 128 + 128 + 320))
        self.assertEqual((cycles["memory reads"], cycles["memory writes"]), (500, 200))
        self.assertEqual(cycles["software maintenance (C)"], 0)
        self.assertEqual(le.estimate(result(), self.base), (1316, 1316 / 20))

    def test_changing_one_coefficient(self):
        # A memory read costing 50 removes 5 * 50 cycles.
        total, per_operation = le.estimate(result(), dict(self.base, memory_read_cycles=50))
        self.assertEqual((total, per_operation), (1066, 53.3))

    def test_no_operations(self):
        empty = result()
        empty["counters"].update(read_ops=0, write_ops=0)
        self.assertIsNone(le.estimate(empty, self.base)[1])

    def test_software_maintenance_cost(self):
        # C = 2 handoffs * 100 + 3 flushed lines * 10 + 4 invalidated lines * 5, in
        # software mode only; the same counters in line mode cost nothing.
        software = result()
        software["configuration"]["mode"] = "software"
        software["counters"].update(handoff_ops=2, dirty_writeback_lines={"software": 3},
                                    invalidated_lines={"software": 4})
        self.assertEqual(le.components(software, self.base)["software maintenance (C)"], 250)
        self.assertEqual(le.estimate(software, self.base)[0], 1316 + 250)
        hardware = dict(software, configuration={"mode": "line"})
        self.assertEqual(le.components(hardware, self.base)["software maintenance (C)"], 0)

    def test_bypassed_miss_costs_its_memory_read_only(self):
        # A miss served by a bypass adds a MemRead and a MemData, 64 payload bytes and a
        # memory read, and no lookup: 10 + 100 + 10 + 64 * 0.125 = 128 cycles, the printed price.
        bypass = result()
        add_memory_read(bypass["counters"], "coherence")
        bypass["model_only_counters"]["bypass"]["bypassed_misses"] = 1
        self.assertEqual(le.memory_fetch_cycles(bypass, self.base), 128)
        self.assertEqual(le.estimate(bypass, self.base)[0], 1316 + 128)
        text = le.report(self.coefficients, [("run (dual)", bypass)])
        self.assertIn("| bypassed misses (skip the directory) | 1 |", text)
        self.assertIn("| modeled cycles of one bypassed miss | 128 |", text)

    def test_overlapped_fill_total(self):
        # Four filled lines, one never used: the additive total charges 4 * 128; the
        # overlapped one removes them and adds back the unused line's read.
        fill = result()
        for _ in range(4):
            add_memory_read(fill["counters"], "prefetch")
        fill["model_only_counters"]["unused_prefetched_lines"] = 1
        total = le.estimate(fill, self.base)[0]
        self.assertEqual(total, 1316 + 4 * 128)
        self.assertEqual(le.overlapped_fill_total(fill, self.base), 1316 + 128)
        self.assertEqual(le.overlapped_fill_total(result(), self.base), 1316)
        self.assertIn("| total with the region fill overlapped | 1444 |",
                      le.report(self.coefficients, [("run (region)", fill)]))

    def test_prefetch_outside_memory_reads_rejected(self):
        stray = result()
        stray["counters"]["traffic_by_opcode"]["GetS"]["prefetch"]["messages"] = 1
        with self.assertRaises(ValueError):
            le.overlapped_fill_total(stray, self.base)

    def test_rtl_and_older_results_leave_cells_blank(self):
        # An RTL result has no model_only_counters and a zero prefetch cause; a result
        # from before the prefetch cause has no overlapped total.
        rtl = result()
        del rtl["model_only_counters"]
        self.assertIsNone(le.bypassed_misses(rtl))
        self.assertEqual(le.overlapped_fill_total(rtl, self.base), 1316)
        older = result()
        for causes in older["counters"]["traffic_by_opcode"].values():
            del causes["prefetch"]
        self.assertIsNone(le.overlapped_fill_total(older, self.base))
        text = le.report(self.coefficients, [("rtl (line)", rtl), ("older (line)", older)])
        self.assertIn("| bypassed misses (skip the directory) |  | 0 |", text)
        self.assertIn("| total with the region fill overlapped | 1316 |  |", text)

    def test_report_states_assumption_and_sweeps(self):
        text = le.report(self.coefficients, [("run-a (line)", result()), ("run-b (line)", result())])
        for expected in ("Modeled latency, additive", "sequential", "not RTL cycles",
                         "| **total modeled cycles** | 1316 | 1316 |", "65.8",
                         "| memory_read_cycles | 50 | 53.3 | 53.3 |",
                         "| memory_read_cycles | 200 | 90.8 | 90.8 |"):
            self.assertIn(expected, text)
        self.assertEqual(text.count("| payload_cycles_per_byte |"), 4)  # base table row + 3 sweep values

    def test_coefficient_file_checks(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-latency-test-"))
        self.addCleanup(shutil.rmtree, directory)
        good = COEFFICIENTS.read_text()
        for name, text in (("missing name", good.replace("cache_hit_cycles:", "cache_hit:")),
                           ("negative", good.replace("value: 4\n", "value: -4\n", 1)),
                           ("no sweep", good.replace("sweep: [2, 4, 8]", "sweep: []"))):
            with self.subTest(name):
                path = directory / "bad.yml"
                path.write_text(text)
                with self.assertRaises(ValueError):
                    le.load_coefficients(path)

    def test_old_counters_rejected(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-latency-test-"))
        self.addCleanup(shutil.rmtree, directory)
        path = directory / "result.json"
        path.write_text(json.dumps(result("diagnostics_v3")))
        with self.assertRaises(ValueError):
            le.load_result(path)
        self.assertEqual(le.main(["--coefficients", str(COEFFICIENTS), str(path)]), 1)

    def test_main_leaves_result_untouched(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-latency-test-"))
        self.addCleanup(shutil.rmtree, directory)
        (directory / "run").mkdir()
        path = directory / "run/result.json"
        path.write_text(json.dumps(result()))
        before = hashlib.sha256(path.read_bytes()).hexdigest()
        out = directory / "estimate.md"
        self.assertEqual(le.main(["--coefficients", str(COEFFICIENTS), "--out", str(out), str(path)]), 0)
        self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), before)
        self.assertEqual(sorted(p.name for p in directory.iterdir()), ["estimate.md", "run"])
        self.assertIn("run (line)", out.read_text())


if __name__ == "__main__":
    unittest.main(verbosity=2)
