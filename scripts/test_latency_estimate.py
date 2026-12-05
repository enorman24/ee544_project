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

    def test_range_policy_software_cost(self):
        # Decision 0021 row 13: a range_policy: trace row with handoff_ops 2, one of which covers
        # a software range, pays one c_handoff: 1 * 100 + 3 * 10 + 4 * 5; the software-mode row
        # with the same counters pays two (250).
        ranges = result()
        ranges["configuration"].update(mode="line", range_policy="trace")
        ranges["counters"].update(handoff_ops=2, dirty_writeback_lines={"software": 3},
                                  invalidated_lines={"software": 4})
        ranges["model_only_counters"]["by_declared_policy"] = {"software_handoff_ops": 1}
        self.assertEqual(le.components(ranges, self.base)["software maintenance (C)"], 150)
        none = dict(ranges, configuration={"mode": "line", "range_policy": "none"})
        self.assertEqual(le.components(none, self.base)["software maintenance (C)"], 0)
        row = self.raw_row("line_ranges", handoff_ops=2, **{"dirty_writeback_lines.software": 3,
                                                            "invalidated_lines.software": 4,
                                                            "by_declared_policy.software_handoff_ops": 1})
        software_row = dict(row, mode="software")
        settings = le.sweep_settings(self.coefficients)
        self.assertEqual(le.row_estimate(row, settings)["modeled_cycles"], 1316 + 150)
        self.assertEqual(le.row_estimate(software_row, settings)["modeled_cycles"], 1316 + 250)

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
        # Neither has self_invalidated_lines: the RTL never counts it, and this older result predates it.
        self.assertIn("| self-invalidated lines (no cost) |  |  |", text)

    def test_self_invalidated_lines_beside_the_totals_at_no_cost(self):
        # A self-invalidating accelerator's HANDOFF drops 3 lines: reported, not charged.
        dropped = result()
        dropped["model_only_counters"]["self_invalidated_lines"] = 3
        self.assertEqual(le.estimate(dropped, self.base)[0], 1316)
        text = le.report(self.coefficients, [("run (line)", dropped)])
        self.assertIn("| self-invalidated lines (no cost) | 3 |", text)
        self.assertIn("| **total modeled cycles** | 1316 |", text)

    def test_report_states_assumption_and_sweeps(self):
        text = le.report(self.coefficients, [("run-a (line)", result()), ("run-b (line)", result())])
        for expected in ("Modeled latency, additive", "sequential", "not RTL cycles",
                         "| **total modeled cycles** | 1316 | 1316 |", "65.8",
                         "| memory_read_cycles | 50 | 53.3 | 53.3 |",
                         "| memory_read_cycles | 200 | 90.8 | 90.8 |"):
            self.assertIn(expected, text)
        self.assertEqual(text.count("| payload_cycles_per_byte |"), 4)  # base table row + 3 sweep values

    def raw_row(self, mode="line", **counters):
        """A raw.csv row: the hand-built result's counters, flattened."""
        flat = le.flatten_counters(result()["counters"])
        flat.update({"workload": "w", "seed": 1, "mode": mode, "read_grant": "exclusive", "budget": "x1",
                     "handoff_ops": 0, "dirty_writeback_lines.software": 0, "invalidated_lines.software": 0},
                    **counters)
        return flat

    def test_raw_csv_row_matches_the_result(self):
        # The same counters as a raw.csv row give the result's 1316 cycles; directory lookups
        # are 16 * 10 of them.
        settings = le.sweep_settings(self.coefficients)
        self.assertEqual(settings[0], self.base)
        self.assertEqual(len(settings), 1 + sum(len(e["sweep"]) for e in self.coefficients.values()))
        estimate = le.row_estimate(self.raw_row(), settings)
        self.assertEqual((estimate["modeled_cycles"], estimate["per_op"][0]), (1316, 1316 / 20))
        self.assertEqual(estimate["busy"][0], 160 / 1316)
        report = le.raw_csv_report(self.coefficients, le.load_link_cost(COEFFICIENTS), [self.raw_row()])[0]
        self.assertEqual({k: report[k] for k in le.RUN_COLUMNS},
                         {"workload": "w", "seed": 1, "mode": "line", "read_grant": "exclusive", "budget": "x1",
                          "region_lines": ""})
        # One coefficient at a time: memory reads at 50 give the least, 1066 / 20; at 200 the
        # most, 1816 / 20. Lookups at 20 cycles give the busiest, 320 / 1476.
        self.assertEqual((report["modeled_cycles_per_op_sweep_min"], report["modeled_cycles_per_op_sweep_max"]),
                         (1066 / 20, 1816 / 20))
        self.assertEqual(report["directory_busy_share_sweep_max"], 320 / 1476)
        self.assertEqual(report["directory_busy_share_sweep_min"], 80 / 1236)
        # A row saved before the accelerator link counters has blank link columns.
        self.assertEqual([report[le.link_column(k, s)] for k, s in ((3, 0), (4, 0), (5, 0), (6, 0), (4, 2))],
                         [None] * 5)

    def link_row(self, back_invalidations=0):
        """Hand case 1 of the accelerator link counters (workloads/tests/README.md): the accelerator
        reads a line no cache holds, read_grant shared: GetS and Commit up, GrantS (64 bytes) and
        CommitAck down, MemRead and MemData; all but the memory messages cross the link.
        back_invalidations adds that many to the cpu role, as case 4's replacement of the
        accelerator's line does."""
        row = {"workload": "w", "seed": 1, "mode": "line", "read_ops": 1, "write_ops": 0, "handoff_ops": 0,
               "cache_read_hits": 0, "cache_write_hits": 0, "directory_demand_lookups": 1,
               "directory_release_lookups": 0, "memory_line_reads": 1, "memory_line_writes": 0,
               "accelerator_back_invalidations.cpu": back_invalidations, "accelerator_back_invalidations.accelerator": 0}
        traffic = {"cache_to_directory": (2, 0), "directory_to_cache": (2, 64), "directory_to_memory": (1, 0),
                   "memory_to_directory": (1, 64)}
        for name in le.LINKS:
            messages, payload = traffic.get(name, (0, 0))
            row |= {f"traffic_by_link.{name}.messages": messages, f"traffic_by_link.{name}.payload_bytes": payload}
            for role in le.ROLES:
                cache_link = name in ("cache_to_directory", "directory_to_cache")
                crossed = traffic[name] if role == "accelerator" and cache_link else (0, 0)
                row |= {f"accelerator_link.{role}.{name}.messages": crossed[0],
                        f"accelerator_link.{role}.{name}.payload_bytes": crossed[1]}
        return row

    def test_accelerator_link_cost_by_hand(self):
        # Case 1 at the base coefficients: lookup 10, 6 messages 60, 128 payload bytes 16,
        # memory read 100: 186. At k = 4 its 4 crossings add 3 x 40 and its 64 crossing payload
        # bytes 3 x 8: 330. k = 1 gives the base exactly.
        link_cost = le.load_link_cost(COEFFICIENTS)
        self.assertEqual(le.link_settings(link_cost), [(3, 0), (4, 0), (5, 0), (6, 0), (4, 2)])
        row = self.link_row()
        self.assertEqual(le.row_estimate(row, [self.base])["modeled_cycles"], 186)
        self.assertEqual(le.link_cycles_per_op(row, self.base, 1, 0), 186)
        self.assertEqual(le.link_cycles_per_op(row, self.base, 4, 0), 330)
        report = le.raw_csv_report(self.coefficients, link_cost, [row])[0]
        self.assertEqual([report[le.link_column(k, s)] for k, s in ((3, 0), (4, 0), (5, 0), (6, 0), (4, 2))],
                         [186 + 2 * 48, 330, 186 + 4 * 48, 186 + 5 * 48, 330])
        # Case 4: one back-invalidation at k = 4 and s = 2 adds 2 x 4 x 10 = 80.
        report = le.raw_csv_report(self.coefficients, link_cost, [self.link_row(1)])[0]
        self.assertEqual(report["modeled_cycles_per_op_link_k4_s2"] - report["modeled_cycles_per_op_link_k4"], 80)

    def test_link_cost_file_checks(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-latency-test-"))
        self.addCleanup(shutil.rmtree, directory)
        good = COEFFICIENTS.read_text()
        self.assertEqual(le.load_link_cost(COEFFICIENTS)["link_factor"]["value"], 1)
        for name, text in (("missing mapping", good.replace("accelerator_link:", "link:")),
                           ("no decider point", good.replace("points: [3, 4, 5, 6]", "points: [3, 5, 6]")),
                           ("not an integer", good.replace("points: [0, 1, 2]", "points: [0, 1.5]"))):
            with self.subTest(name):
                path = directory / "bad.yml"
                path.write_text(text)
                with self.assertRaises(ValueError):
                    le.load_link_cost(path)
                # The sweep's coefficients never read the mapping.
                self.assertEqual(le.load_coefficients(path), self.coefficients)

    def test_raw_csv_software_rows(self):
        # C applies to every software mode, from the flat counters; a row with no lookups is
        # never busy.
        for mode in ("software_uncached", "software_mixed"):
            with self.subTest(mode):
                row = self.raw_row(mode, handoff_ops=2, **{"dirty_writeback_lines.software": 3,
                                                           "invalidated_lines.software": 4,
                                                           "directory_demand_lookups": 0,
                                                           "directory_release_lookups": 0})
                estimate = le.row_estimate(row, le.sweep_settings(self.coefficients))
                self.assertEqual(estimate["modeled_cycles"], 1316 + 250 - 160)
                self.assertEqual(set(estimate["busy"]), {0})

    def test_main_reads_raw_csv(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-latency-test-"))
        self.addCleanup(shutil.rmtree, directory)
        row = self.raw_row(budget="2")
        raw = directory / "raw.csv"
        raw.write_text(",".join(row) + "\n" + ",".join(str(v) for v in row.values()) + "\n")
        self.assertEqual(le.read_raw_csv(raw)[0]["budget"], "2")  # a budget label stays text
        out = directory / "estimate.csv"
        self.assertEqual(le.main(["--coefficients", str(COEFFICIENTS), "--raw-csv", str(raw), "--out", str(out)]), 0)
        lines = out.read_text().splitlines()
        self.assertEqual(lines[0], "workload,seed,mode,read_grant,budget,region_lines,modeled_cycles,"
                                   "modeled_cycles_per_op,modeled_cycles_per_op_sweep_min,"
                                   "modeled_cycles_per_op_sweep_max,directory_busy_share,"
                                   "directory_busy_share_sweep_min,directory_busy_share_sweep_max,"
                                   "modeled_cycles_per_op_link_k3,modeled_cycles_per_op_link_k4,"
                                   "modeled_cycles_per_op_link_k5,modeled_cycles_per_op_link_k6,"
                                   "modeled_cycles_per_op_link_k4_s2")
        self.assertTrue(lines[1].startswith("w,1,line,exclusive,2,,1316,65.8,"))
        self.assertTrue(lines[1].endswith(",,,,,"))  # no accelerator link counters in this row
        with self.assertRaises(SystemExit):
            le.main(["--coefficients", str(COEFFICIENTS), "--raw-csv", str(raw), "x.json"])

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
