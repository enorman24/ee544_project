#!/usr/bin/env python3
"""Tests for rtl_latency.py's table and configuration logic on hand-built
records (no VCS, no simulation)."""

import contextlib
import io
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

import yaml

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import compare_modes  # noqa: E402
import rtl_latency as rl  # noqa: E402

MODES = ("line", "region", "dual")


def record(mode, sim_seed, latency, workload="handoff-tiny", status="PASS", budget="full"):
    return {"workload": workload, "experiment_seed": 1, "budget": budget, "read_grant": "shared",
            "mode": mode, "simulation_seed": sim_seed, "status": status,
            "latency_cycles": {op: {"count": c, "sum": s, "max": m} for op, (c, s, m) in latency.items()}}


class TableTest(unittest.TestCase):
    def test_pools_seeds_and_workloads(self):
        records = [
            record("line", 1, {"read": (2, 10, 7), "write": (1, 4, 4)}),
            record("line", 2, {"read": (2, 14, 9), "write": (1, 6, 6)}),
            record("region", 1, {"read": (2, 20, 12), "write": (1, 5, 5)}),
            record("region", 2, {"read": (2, 22, 15), "write": (1, 5, 5)}),
            record("dual", 1, {"read": (2, 12, 8), "write": (1, 4, 4)}),
            record("dual", 2, {"read": (2, 12, 6), "write": (1, 4, 4)}),
            record("line", 1, {"read": (1, 3, 3)}, workload="gemm-tiny"),
            record("region", 1, {"read": (1, 30, 30)}, workload="gemm-tiny"),
            record("dual", 1, {"read": (1, 5, 5)}, workload="gemm-tiny"),
        ]
        rows = rl.latency_table(records, MODES)
        keys = [(r["workload"], r["operation"]) for r in rows]
        # read before write; no handoff row, since no record has one.
        self.assertEqual(keys, [("handoff-tiny", "read"), ("handoff-tiny", "write"),
                                ("gemm-tiny", "read"), ("all", "read"), ("all", "write")])
        read = rows[0]
        self.assertEqual(read["count"], 4)
        self.assertEqual(read["modes"]["line"], {"count": 4, "sum": 24, "max": 9, "mean": 6.0})
        self.assertEqual(read["modes"]["region"]["max"], 15)
        self.assertEqual(read["modes"]["region"]["mean"], 10.5)
        everything = rows[3]
        self.assertEqual((everything["count"], everything["modes"]["region"]["sum"],
                          everything["modes"]["region"]["max"]), (5, 72, 30))

    def test_group_with_a_failed_run_is_left_out(self):
        # Seed 2's region run failed: seed 2 counts for no mode, so the modes still agree.
        records = [record(m, 1, {"read": (2, 10, 6)}) for m in MODES]
        records += [record("line", 2, {"read": (2, 50, 40)}), record("dual", 2, {"read": (2, 50, 40)}),
                    record("region", 2, {}, status="FAIL")]
        rows = rl.latency_table(records, MODES)
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0]["count"], 2)
        self.assertEqual(rows[0]["modes"]["line"]["max"], 6)

    def test_counts_that_differ_between_modes_raise(self):
        records = [record("line", 1, {"read": (2, 10, 6)}), record("region", 1, {"read": (3, 10, 6)}),
                   record("dual", 1, {"read": (2, 10, 6)})]
        with self.assertRaises(ValueError):
            rl.latency_table(records, MODES)

    def test_markdown(self):
        rows = rl.latency_table([record(m, 1, {"handoff": (3, 10, 5)}) for m in MODES], MODES)
        lines = rl.markdown_table(rows, MODES).splitlines()
        self.assertEqual(lines[0], "| workload | budget | read grant | operation | count | line mean | line max "
                                   "| region mean | region max | dual mean | dual max |")
        self.assertEqual(lines[2], "| handoff-tiny | full | shared | handoff | 3 | 3.3 | 5 | 3.3 | 5 | 3.3 | 5 |")


class ConfigTest(unittest.TestCase):
    def test_default_experiment(self):
        experiment = yaml.safe_load((ROOT / "configs/experiments/mode-compare-tiny.yml").read_text())
        base = compare_modes.read_flat_config(ROOT / experiment["base_config"])
        runs, skipped = rl.rtl_runs(dict(experiment, modes=["line", "region", "dual", "software"]), base)
        self.assertEqual(skipped, ["software"])
        self.assertEqual({run["mode"] for run in runs}, set(MODES))
        # Workloads share one configuration file per seed, budget, grant and mode.
        texts = {}
        for run in runs:
            texts.setdefault(rl.config_name(run), set()).add(rl.config_text(run, "x.yml"))
        self.assertEqual(len(texts), 2 * 2 * 3)
        self.assertTrue(all(len(t) == 1 for t in texts.values()))
        # The equal-storage capacities of make compare: full budget, region gets 17 entries.
        region = next(r for r in runs if r["budget"] == "full" and r["mode"] == "region")
        self.assertEqual(region["config"]["directory_region_entries"], 17)

    def test_rtl_latency_experiment_runs_every_rtl_mode(self):
        experiment = yaml.safe_load((ROOT / "configs/experiments/rtl-latency-tiny.yml").read_text())
        base = compare_modes.read_flat_config(ROOT / experiment["base_config"])
        runs, skipped = rl.rtl_runs(experiment, base)
        self.assertEqual(skipped, [])
        self.assertEqual(list(dict.fromkeys(run["mode"] for run in runs)), list(rl.RTL_MODES))
        full = {r["mode"]: r["config"] for r in runs if r["budget"] == "full"}
        self.assertEqual((full["region_sectored"]["mode"], full["region_sectored"]["region_entry"]),
                         ("region", "sectored"))
        self.assertEqual((full["dual_pool_merge"]["dual_pool_entries"], full["dual_pool_merge"]["dual_merge"]),
                         (15, "lazy"))
        self.assertEqual(full["dual_bypass_charged"]["owner_bypass_entries"], 2)
        # The region buffer: coarse region mode with the tables; charged, its one
        # region table still has entries at the half budget.
        self.assertEqual((full["region_buffer"]["mode"], full["region_buffer"]["region_entry"],
                          full["region_buffer"]["owner_bypass_entries"]), ("region", "coarse", 2))
        half = {r["mode"]: r["config"] for r in runs if r["budget"] == "half"}
        self.assertGreater(half["region_buffer_charged"]["directory_region_entries"], 0)
        self.assertLess(half["region_buffer_charged"]["directory_region_entries"],
                        half["region_buffer"]["directory_region_entries"])
        # The probe filters: the resync and a 16-bit, 64-Commit split filter,
        # and at the half budget every charged twin still has both tables.
        self.assertEqual((full["dual_bypass_resync_split"]["bypass_resync"],
                          full["dual_bypass_resync_split"]["split_filter_bits"],
                          full["dual_bypass_resync_split"]["split_filter_period"]), ("held_mask", 16, 64))
        for mode in ("dual_bypass_resync_charged", "dual_bypass_split_charged", "dual_bypass_resync_split_charged"):
            self.assertGreater(half[mode]["directory_line_entries"], 0, mode)
            self.assertGreater(half[mode]["directory_region_entries"], 0, mode)
        # The non-inclusive filter: 16 counters of 4 bits, charged, and at the
        # half budget each hidden mode still has a set of each of its tables.
        for mode in ("line_hidden", "dual_hidden"):
            self.assertEqual((full[mode]["hidden_filter_buckets"], full[mode]["hidden_filter_counter_bits"]),
                             (16, 4), mode)
            self.assertGreaterEqual(half[mode]["directory_line_entries"], half[mode]["directory_line_ways"], mode)
        self.assertLess(full["line_hidden"]["directory_line_entries"], full["line"]["directory_line_entries"])
        self.assertGreaterEqual(half["dual_hidden"]["directory_region_entries"],
                                half["dual_hidden"]["directory_region_ways"])

    def test_sram_tables_skip_the_rejected_modes(self):
        experiment = yaml.safe_load((ROOT / "configs/experiments/rtl-latency-tiny.yml").read_text())
        base = compare_modes.read_flat_config(ROOT / experiment["base_config"])
        runs, skipped = rl.rtl_runs(experiment, base, "sram")
        ran = list(dict.fromkeys(run["mode"] for run in runs))
        self.assertEqual(ran, ["line", "region", "dual", "dual_merge", "dual_pool", "dual_pool_merge"])
        self.assertEqual(sorted(skipped + ran), sorted(rl.RTL_MODES))

    def test_sram_counts_summed_per_mode(self):
        records = [dict(record("line", seed, {"read": (1, 3, 3)}), sram_counts=dict.fromkeys(
            rl.rtl_test.SRAM_COUNTS, seed)) for seed in (1, 2)]
        records.append(dict(record("line", 3, {"read": (1, 3, 3)}, status="FAIL"),
                            sram_counts=dict.fromkeys(rl.rtl_test.SRAM_COUNTS, 100)))
        table = rl.sram_counts_table(records, ["line"])
        self.assertEqual(table.splitlines()[-1], "| line | " + " | ".join(["3"] * len(rl.rtl_test.SRAM_COUNTS))
                         + " |")

    def test_dry_run_runs_nothing(self):
        out = Path(tempfile.mkdtemp(prefix="dgc-rtl-latency-test-")) / "out"
        self.addCleanup(shutil.rmtree, out.parent)
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            code = rl.main(["--dry-run", "--seeds", "1", "--out", str(out),
                            "--experiment", "configs/experiments/mode-compare-tiny.yml"])
        self.assertEqual(code, 0)
        self.assertFalse(out.exists())
        text = printed.getvalue()
        self.assertIn("modes: line, region, dual\n", text)
        self.assertIn("  full region: s1-full-exclusive-region, region mode, line 16/16, region 17/17", text)
        # Seven workloads, two budgets, two grants, three modes, one seed.
        names = text.split("cases (84):\n")[1].splitlines()
        self.assertEqual(len(names), 84)
        self.assertEqual(names[0], "handoff-tiny/s1/full-exclusive/line/seed1")


if __name__ == "__main__":
    unittest.main()
