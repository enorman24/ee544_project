#!/usr/bin/env python3
"""Tests for rtl_latency.py's table and configuration logic on hand-built
records (no VCS, no simulation)."""

from pathlib import Path
import sys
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


if __name__ == "__main__":
    unittest.main()
