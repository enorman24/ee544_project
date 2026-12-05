#!/usr/bin/env python3
"""Tests for software_baseline.py on small raw.csv files written here (no model run)."""

import csv
import math
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import latency_estimate as le  # noqa: E402
import software_baseline as sb  # noqa: E402

COUNTERS = ["read_ops", "write_ops", "handoff_ops", "cache_read_hits", "cache_write_hits",
            "directory_demand_lookups", "directory_release_lookups", "memory_line_reads",
            "memory_line_writes", "dirty_writeback_lines.software", "invalidated_lines.software",
            *(f"traffic_by_link.{link}.{kind}" for link in le.LINKS for kind in ("messages", "payload_bytes")),
            *(f"traffic_by_opcode.{op}.coherence.messages" for op in sb.CLOSING_MESSAGES)]

# Saved counters of the headline and headline-v2 comparisons, seed 1 at x0.5: only those the
# cost model reads, closing messages summed over causes. Their old-charge k* is 3.6 and 0.3.
SAVED = {
    "flag_queue-headline": {
        "line": [524800, 524800, 4608, 458752, 458752, 132096, 36399, 65540, 66044, 0, 0, 495188, 4226816,
                 363100, 4194560, 66044, 4226816, 131584, 4226816, 131584, 4194560, 132096, 132096, 66044,
                 36399],
        "region": [524800, 524800, 4608, 458752, 458764, 132084, 97579, 127232, 66044, 0, 0, 433433, 4226816,
                   362537, 8142848, 4852, 310528, 193276, 4226816, 193276, 8142848, 132084, 132084, 66044,
                   97579],
        "dual": [524800, 524800, 4608, 458752, 458752, 132096, 0, 65524, 66044, 0, 0, 512748, 4226816,
                 380660, 4193536, 66044, 4226816, 131568, 4226816, 131568, 4193536, 132096, 132096, 66044, 0],
        "software": [524800, 524800, 4608, 458752, 459280, 0, 0, 131568, 66048, 66048, 512, 0, 0, 0, 0, 0, 0,
                     197616, 4227072, 197616, 8420352, 0, 0, 66048, 0]},
    "taskq_steal-headline": {
        "line": [405880, 405910, 28922, 349264, 342336, 120190, 0, 40271, 56615, 0, 0, 451002, 3623360,
                 331290, 2577344, 63097, 4038208, 96886, 3623360, 96886, 2577344, 120190, 120190, 56615, 0],
        "region": [405880, 405910, 28922, 347896, 346229, 117665, 0, 97735, 63556, 0, 0, 332329, 4067584,
                   258300, 6255040, 10473, 670272, 161291, 4067584, 161291, 6255040, 117665, 117665, 63556, 0],
        "dual": [405880, 405910, 28922, 349264, 342336, 120190, 0, 40271, 56615, 0, 0, 451002, 3623360,
                 331290, 2577344, 63097, 4038208, 96886, 3623360, 96886, 2577344, 120190, 120190, 56615, 0],
        "software": [405880, 405910, 28922, 347792, 355651, 0, 0, 108347, 64249, 64249, 100116, 0, 0, 0, 0,
                     0, 0, 172596, 4111936, 172596, 6934208, 0, 0, 64249, 0]},
}


def row(workload, mode, seed=1, budget="x0.5", trace="t", **counters):
    """A raw.csv row: every counter 0 unless given (dots in names as double underscores)."""
    software = mode in le.SOFTWARE_MODES
    out = {"workload": workload, "seed": seed, "mode": mode, "read_grant": "" if software else "exclusive",
           "budget": "" if software else budget, "trace_sha256": trace, **{c: 0 for c in COUNTERS}}
    out.update({name.replace("__", "."): value for name, value in counters.items()})
    return out


def write_raw(directory, rows):
    path = Path(directory) / "raw.csv"
    path.parent.mkdir(parents=True, exist_ok=True)
    columns = list(dict.fromkeys(c for r in rows for c in r))
    with open(path, "w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, columns)
        writer.writeheader()
        writer.writerows(rows)
    return path


def saved_rows():
    return [{**row(workload, mode, trace=workload), **dict(zip(COUNTERS, values))}
            for workload, modes in SAVED.items() for mode, values in modes.items()]


class SoftwareBaselineTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.coefficients = le.load_coefficients(le.COEFFICIENTS_FILE)
        self.base = {n: e["value"] for n, e in self.coefficients.items()}

    def tearDown(self):
        self.tmp.cleanup()

    def records(self, paths):
        link_points = le.load_link_cost(le.COEFFICIENTS_FILE)["link_factor"]["points"]
        return {(r["workload"], r["variant"]): r for r in
                (sb.seed_record(cell, seed, sw, hw, self.coefficients, link_points, lambda _row: (0, 0))
                 for cell, seed, sw, hw in sb.cells(sb.index_rows(paths)))}

    def saved(self):
        return self.records([write_raw(Path(self.tmp.name) / "headline", saved_rows())])

    def test_old_charge_reproduces_saved_break_evens(self):
        records = self.saved()
        flag = records[("flag_queue-headline", "software")]
        taskq = records[("taskq_steal-headline", "software")]
        self.assertEqual(round(flag["kstar_old_serial"], 1), 3.6)
        self.assertEqual(flag["best_mode"], "dual")
        self.assertEqual(round(taskq["kstar_old_serial"], 1), 0.3)
        self.assertEqual(taskq["best_mode"], "line")
        # C_unit under the old charge is all of C at the base coefficients, per READ/WRITE.
        sw = SAVED["taskq_steal-headline"]["software"]
        c = 100 * sw[2] + 10 * sw[9] + 5 * sw[10]
        self.assertAlmostEqual(taskq["C_unit_old_serial"], c / (sw[0] + sw[1]))

    def test_new_charge_cancels_the_handoff_cost(self):
        records = self.saved()
        for (workload, _), record in records.items():
            sw = SAVED[workload]["software"]
            ops = sw[0] + sw[1]
            self.assertAlmostEqual(record["C_unit_new_serial"], (10 * sw[9] + 5 * sw[10]) / ops)
            self.assertAlmostEqual(record["kstar_new_serial"],
                                   (record["B_new_serial"] - record["H_sw_new_serial"]) / record["C_unit_new_serial"])
            # Both sides pay handoffs x c_handoff, so B - H_sw equals the old charge's.
            self.assertAlmostEqual(record["B_new_serial"] - record["H_sw_new_serial"],
                                   record["B_old_serial"] - record["H_sw_old_serial"])
            # c_handoff = 1200 changes k* only under the old charge.
            self.assertAlmostEqual(record["kstar_new_handoff1200"], record["kstar_new_serial"])
            self.assertLess(record["kstar_old_handoff1200"], record["kstar_old_serial"])
        self.assertEqual(round(records[("flag_queue-headline", "software")]["kstar_new_serial"], 1), 6.1)
        self.assertEqual(round(records[("taskq_steal-headline", "software")]["kstar_new_serial"], 1), 1.0)

    def test_critical_path_drops_the_closing_messages(self):
        records = self.saved()
        for (workload, _), record in records.items():
            modes = SAVED[workload]
            sw = modes["software"]
            ops = sw[0] + sw[1]
            closing = {m: 10 * sum(v[-4:]) / ops for m, v in modes.items()}
            self.assertAlmostEqual(record["H_sw_old_critical"], record["H_sw_old_serial"] - closing["software"])
            serial = {m: sum(sb.priced(r, self.base, "old", "serial")) for m, r in rows_by_mode(workload).items()}
            self.assertAlmostEqual(record["B_old_critical"],
                                   min(serial[m] - closing[m] for m in ("line", "region", "dual")))
        self.assertEqual(round(records[("flag_queue-headline", "software")]["kstar_old_critical"], 1), 0.9)
        self.assertEqual(round(records[("taskq_steal-headline", "software")]["kstar_old_critical"], 1), -0.3)

    def test_grid_brackets_base_and_link_points_need_counters(self):
        for record in self.saved().values():
            for tag in ("old_serial", "new_serial", "old_critical", "new_critical"):
                self.assertLessEqual(record[f"kstar_grid_min_{tag}"], record[f"kstar_{tag}"])
                self.assertGreaterEqual(record[f"kstar_grid_max_{tag}"], record[f"kstar_{tag}"])
            self.assertIsNone(record["kstar_new_link_k4"])

    def test_break_even_by_hand(self):
        # Software: one memory read and two flushed lines; line: two memory reads. New charge,
        # serial: software 100 + 2 c_flush against 200, so c_flush 50 and k* = 100 / 20 = 5;
        # in memory_read_cycles, x + 20 = 2x at x = 20.
        rows = [row("w", "software", memory_line_reads=1, dirty_writeback_lines__software=2,
                    read_ops=10, handoff_ops=3),
                row("w", "line", memory_line_reads=2, read_ops=10, handoff_ops=3)]
        record = self.records([write_raw(Path(self.tmp.name) / "e", rows)])[("w", "software")]
        self.assertAlmostEqual(record["kstar_new_serial"], 5)
        self.assertAlmostEqual(record["kstar_line_new_serial"], 5)
        self.assertEqual(record["break_even_software_flush_cycles"], "50")
        self.assertEqual(record["break_even_memory_read_cycles"], "20")
        self.assertEqual(record["break_even_software_handoff_cycles"], "none")
        self.assertAlmostEqual(record["diff_best_memory_line_reads"], -0.1)
        self.assertAlmostEqual(record["software_flushed_lines"], 0.2)

    def test_no_maintenance_leaves_k_star_blank(self):
        rows = [row("w", "software", memory_line_reads=1, read_ops=10),
                row("w", "line", memory_line_reads=2, read_ops=10)]
        record = self.records([write_raw(Path(self.tmp.name) / "e", rows)])[("w", "software")]
        self.assertIsNone(record["kstar_new_serial"])

    def test_uncached_variant_meets_uncached_hardware(self):
        rows = [row("w", "software_uncached", memory_line_reads=4, dirty_writeback_lines__software=1,
                    read_ops=10),
                row("w", "line", memory_line_reads=1, read_ops=10),
                row("w", "line_uncached", memory_line_reads=5, read_ops=10)]
        record = self.records([write_raw(Path(self.tmp.name) / "e", rows)])[("w", "software_uncached")]
        self.assertEqual(record["best_mode"], "line_uncached")
        self.assertAlmostEqual(record["kstar_new_serial"], 10)

    def test_mixed_variant_meets_mixed_hardware(self):
        rows = [row("w", "software_mixed", memory_line_reads=4, dirty_writeback_lines__software=1,
                    read_ops=10),
                row("w", "line_uncached", memory_line_reads=1, read_ops=10),
                row("w", "line_mixed", memory_line_reads=5, read_ops=10)]
        record = self.records([write_raw(Path(self.tmp.name) / "e", rows)])[("w", "software_mixed")]
        self.assertEqual(record["best_mode"], "line_mixed")
        self.assertAlmostEqual(record["kstar_new_serial"], 10)

    def test_chunks_join_and_repeats_are_refused(self):
        root = Path(self.tmp.name)
        a = write_raw(root / "batch2-headline--w-s1", [row("w", "software", trace="a", read_ops=1)])
        b = write_raw(root / "batch2-headline--w-s2", [row("w", "line", seed=1, trace="a", read_ops=1)])
        self.assertEqual(sb.experiment_name(a), "batch2-headline")
        self.assertEqual(sb.experiment_name(root / "batch2-headline-s1" / "raw.csv"), "batch2-headline")
        self.assertEqual(len(list(sb.cells(sb.index_rows([a, b])))), 1)
        with self.assertRaises(ValueError):
            sb.index_rows([a, a])
        c = write_raw(root / "other--w-s1", [row("w", "software", trace="a", read_ops=1),
                                             row("w", "line", trace="b", read_ops=1)])
        with self.assertRaises(ValueError):
            list(sb.cells(sb.index_rows([c])))

    def test_cohmeleon_form(self):
        # New charge, serial: every mode pays 100 for its one HANDOFF. Workload a: reference
        # 4 reads = 500 cycles, line 1 read = 200: (0.4, 0.25). Workload b: 900 + 100 against
        # 400 + 100: (0.5, 4/9). Geometric means sqrt(0.2) and 1/3.
        rows = [row("a", "software_uncached", trace="a", read_ops=10, handoff_ops=1, memory_line_reads=4),
                row("a", "line", trace="a", read_ops=10, handoff_ops=1, memory_line_reads=1),
                row("b", "software_uncached", trace="b", read_ops=10, handoff_ops=1, memory_line_reads=9),
                row("b", "line", trace="b", read_ops=10, handoff_ops=1, memory_line_reads=4)]
        experiments = sb.index_rows([write_raw(Path(self.tmp.name) / "e", rows)])
        out = sb.cohmeleon_rows(experiments, self.coefficients, lambda _row: (0, 0))
        line = [r for r in out if r["mode"] == "line"]
        self.assertEqual(sorted(round(r["cycles_ratio_serial"], 6) for r in line), [0.4, 0.5])
        self.assertAlmostEqual(sb.geometric_mean([r["cycles_ratio_serial"] for r in line]), math.sqrt(0.2))
        self.assertAlmostEqual(sb.geometric_mean([r["memory_ratio"] for r in line]), 1 / 3)
        self.assertEqual({r["cycles_ratio_serial"] for r in out if r["mode"] == "software_uncached"}, {1.0})
        text = sb.markdown([], out, self.coefficients, "", ["e/raw.csv"])
        self.assertIn("| e | line | exclusive | x0.5 |  | 2 | 0.447 | 0.447 | 0.333 |", text)
        self.assertIn("Workloads: synthetic; no synthetic column for a, b.", text)

    def test_cohmeleon_mean_counts_each_workload_once(self):
        # Workload a has three seeds at ratio 0.4 and b one at 0.9: the mean is sqrt(0.4 x 0.9),
        # not the four-seed mean.
        rows = [row("b", "software_uncached", trace="b", read_ops=10, memory_line_reads=10),
                row("b", "line", trace="b", read_ops=10, memory_line_reads=9)]
        for seed in (1, 2, 3):
            rows += [row("a", "software_uncached", seed=seed, trace="a", read_ops=10, memory_line_reads=5),
                     row("a", "line", seed=seed, trace="a", read_ops=10, memory_line_reads=2)]
        experiments = sb.index_rows([write_raw(Path(self.tmp.name) / "e", rows)])
        out = sb.cohmeleon_rows(experiments, self.coefficients, lambda _row: (0, 0))
        text = sb.markdown([], out, self.coefficients, "", ["e/raw.csv"])
        self.assertIn(f"| e | line | exclusive | x0.5 |  | 2 | {math.sqrt(0.36):.3g} |", text)

    def test_scan_charge_adds_to_software_maintenance(self):
        rows = [row("w", "software", memory_line_reads=1, dirty_writeback_lines__software=2, read_ops=10),
                row("w", "line", memory_line_reads=2, read_ops=10)]
        experiments = sb.index_rows([write_raw(Path(self.tmp.name) / "e", rows)])
        (cell, seed, sw, hw), = sb.cells(experiments)
        result = sb.break_even(sw, hw, self.base, "new", "serial",
                               lambda r: (30, 2) if r["mode"] == "software" else (0, 0))
        self.assertAlmostEqual(result["C_unit"], (20 + 60) / 10)
        self.assertAlmostEqual(result["kstar"], 100 / 80)

    def test_main_writes_the_report(self):
        path = write_raw(Path(self.tmp.name) / "headline", saved_rows())
        out = Path(self.tmp.name) / "report.md"
        self.assertEqual(sb.main(["--out", str(out), "--csv", str(Path(self.tmp.name) / "s.csv"), str(path)]), 0)
        text = out.read_text(encoding="utf-8")
        self.assertIn("Modeled, model only", text)
        self.assertIn("Scan not priced", text)
        self.assertNotIn("beats", text)


def rows_by_mode(workload):
    return {mode: {**row(workload, mode, trace=workload), **dict(zip(COUNTERS, values))}
            for mode, values in SAVED[workload].items()}


if __name__ == "__main__":
    unittest.main()
