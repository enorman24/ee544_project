#!/usr/bin/env python3
"""Tests for compare_modes.py: storage bits, budget selection, expansion, aggregation.

Run by `make model-test`. Aggregation uses a fake result set, so no model run is
needed; `make compare` with the tiny experiment is the end-to-end check.
"""

import csv
from pathlib import Path
import re
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import compare_modes as cm  # noqa: E402

DEFAULT = cm.read_flat_config(ROOT / "configs/default.yml")
SMALL = cm.read_flat_config(ROOT / "configs/workloads-small.yml")
FLAT_LINE = re.compile(r"^(#.*|[a-z0-9_]+: ([0-9]+|[a-z][a-z0-9_]*))$")


class TrackingBitsTest(unittest.TestCase):
    def test_metrics_example(self):
        # docs/metrics.md: 500 (line), 118 (region), 622 (dual) for configs/default.yml.
        self.assertEqual([cm.tracking_bits(dict(DEFAULT, mode=m)) for m in cm.MODES],
                         [500, 118, 622])

    def test_inactive_table_costs_nothing(self):
        for field, mode in (("directory_region_entries", "line"), ("directory_line_entries", "region")):
            for entries in (1, 9, 1000):
                with self.subTest(field=field, entries=entries):
                    self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode=mode, **{field: entries})),
                                     cm.tracking_bits(dict(DEFAULT, mode=mode)))

    def test_one_entry_has_no_pointer(self):
        self.assertEqual(cm.pointer_bits(1), 0)
        self.assertEqual(cm.pointer_bits(2), 1)
        self.assertEqual(cm.pointer_bits(128), 7)
        self.assertEqual(cm.pointer_bits(129), 8)
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="line", directory_line_entries=1)), 31)

    def test_unsupported_mode(self):
        with self.assertRaises(ValueError):
            cm.tracking_bits(dict(DEFAULT, mode="software"))


class BudgetTest(unittest.TestCase):
    def capacities(self, base, mode, line_entries):
        budget, config = cm.budget_capacities(base, mode, line_entries)
        return budget, config["directory_line_entries"], config["directory_region_entries"], config

    def test_plan_example(self):
        # Plan decision 3: workloads-small geometry, L = 128.
        for mode, bits, line, region in (("line", 3975, 128, 32), ("region", 3952, 128, 136),
                                         ("dual", 3946, 63, 66)):
            with self.subTest(mode=mode):
                budget, l, e, config = self.capacities(SMALL, mode, 128)
                self.assertEqual((budget, cm.tracking_bits(config)), (3975, bits))
                # Inactive fields keep the base value.
                self.assertEqual((l, e), (line if mode != "region" else SMALL["directory_line_entries"],
                                          region if mode != "line" else SMALL["directory_region_entries"]))

    def test_chosen_capacity_is_largest_that_fits(self):
        for base in (DEFAULT, SMALL):
            for line_entries in (base["cache_lines_per_agent"], 2 * base["cache_lines_per_agent"]):
                budget, _, _, region = self.capacities(base, "region", line_entries)
                _, line, _, dual = self.capacities(base, "dual", line_entries)
                with self.subTest(base=base["memory_bytes"], line_entries=line_entries):
                    self.assertLessEqual(cm.tracking_bits(region), budget)
                    over = dict(region, directory_region_entries=region["directory_region_entries"] + 1)
                    self.assertGreater(cm.tracking_bits(over), budget)
                    half = {"mode": "line", **{k: dual[k] for k in dual if k != "mode"}}
                    self.assertLessEqual(2 * cm.line_table_bits(half, dual["directory_line_entries"]), budget)
                    self.assertGreater(2 * cm.line_table_bits(half, dual["directory_line_entries"] + 1), budget)
                    self.assertLessEqual(2 * cm.region_table_bits(dual, dual["directory_region_entries"], "dual"), budget)
                    self.assertGreater(2 * cm.region_table_bits(dual, dual["directory_region_entries"] + 1, "dual"), budget)
                    self.assertLessEqual(cm.tracking_bits(dual), budget)

    def test_budget_too_small(self):
        with self.assertRaises(ValueError):
            cm.largest_entries(lambda n: cm.region_table_bits(DEFAULT, n, "dual"), 10)


class ExpansionTest(unittest.TestCase):
    def experiment(self, **override):
        return {"workloads": ["handoff-tiny", "gemm-tiny"], "seeds": [1, 2], "modes": list(cm.MODES),
                "read_grants": ["exclusive", "shared"], "budgets": {"full": 2, "half": 1},
                "full_check_every": 1000, "base_config": "configs/default.yml"} | override

    def test_run_count_order_and_fields(self):
        runs = cm.expand(self.experiment(), DEFAULT)
        self.assertEqual(len(runs), 2 * 2 * 2 * 2 * 3)
        self.assertEqual(len({r["run_id"] for r in runs}), len(runs))
        self.assertEqual([r["mode"] for r in runs[:3]], ["line", "region", "dual"])
        for run in runs:
            self.assertEqual(list(run["config"]), list(cm.CONFIG_FIELDS))
            self.assertEqual(run["config"]["seed"], run["seed"])
            self.assertEqual(run["config"]["read_grant"], run["read_grant"])
            self.assertLessEqual(cm.tracking_bits(run["config"]), run["budget_bits"])
            for field in ("memory_bytes", "line_bytes", "region_lines", "cache_lines_per_agent"):
                self.assertEqual(run["config"][field], DEFAULT[field])

    def test_budgets_follow_line_mode(self):
        by_budget = {(r["budget"], r["mode"]): r for r in cm.expand(self.experiment(), DEFAULT)}
        self.assertEqual(by_budget["full", "line"]["config"]["directory_line_entries"], 16)
        self.assertEqual(by_budget["half", "line"]["config"]["directory_line_entries"], 8)
        self.assertEqual(by_budget["full", "line"]["budget_bits"], 500)
        for budget in ("full", "half"):
            self.assertEqual(by_budget[budget, "region"]["budget_bits"],
                             by_budget[budget, "line"]["budget_bits"])
            self.assertEqual(cm.tracking_bits(by_budget[budget, "line"]["config"]),
                             by_budget[budget, "line"]["budget_bits"])

    def test_flat_config_text_is_flat_subset(self):
        run = cm.expand(self.experiment(), DEFAULT)[1]
        lines = cm.flat_config_text(run).splitlines()
        self.assertTrue(all(FLAT_LINE.match(line) for line in lines), lines)
        self.assertEqual(len([l for l in lines if not l.startswith("#")]), 9)
        self.assertEqual(cm.yaml.safe_load(cm.flat_config_text(run)), run["config"])

    def test_experiment_files_load(self):
        for name in ("mode-compare", "mode-compare-tiny"):
            experiment = cm.load_experiment(ROOT / f"configs/experiments/{name}.yml")
            base = cm.read_flat_config(ROOT / experiment["base_config"])
            runs = cm.expand(experiment, base)
            self.assertEqual(len(runs), len(experiment["workloads"]) * len(experiment["seeds"]) * 12)
        full = cm.load_experiment(ROOT / "configs/experiments/mode-compare.yml")
        self.assertEqual(len(cm.expand(full, SMALL)), 324)

    def test_rejects_bad_experiments(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        good = (ROOT / "configs/experiments/mode-compare-tiny.yml").read_text()
        for name, text in (("unknown key", good + "extra: 1\n"),
                           ("bad mode", good.replace("[line, region, dual]", "[line, software]")),
                           ("bad workload", good.replace("handoff-tiny", "nope-tiny")),
                           ("bad budget", good.replace("full: 2", "full: 0")),
                           ("bad seeds", good.replace("seeds: [1]", "seeds: []"))):
            with self.subTest(name):
                path = directory / "bad.yml"
                path.write_text(text)
                with self.assertRaises(ValueError):
                    cm.load_experiment(path)


COUNTERS = {
    "read_ops": 600, "write_ops": 400, "handoff_ops": 7, "cache_read_hits": 0, "cache_write_hits": 0,
    "cache_data_misses": 0, "cache_permission_misses": 5, "directory_demand_lookups": 100,
    "directory_release_lookups": 0, "memory_line_reads": 50, "memory_line_writes": 20,
    "downgraded_lines": 10, "invalidated_lines": {"coherence": 30, "cache_replacement": 4,
                                                  "directory_replacement": 2, "split_replacement": 0},
    "dirty_writeback_lines": {"coherence": 8, "cache_replacement": 1, "directory_replacement": 1,
                              "split_replacement": 0},
    "false_invalidated_lines": 6, "collateral_downgraded_lines": 3, "line_directory_evictions": 2,
    "region_directory_evictions": 0, "peak_line_entries_live": 10, "peak_region_entries_live": 0,
    "split_line_allocations": 0, "split_owner_transfers": 0,
}
STATS = {"region_lines": 4, "lines_touched": 40, "lines_touched_by_agent": [30, 20],
         "lines_touched_by_both": 10, "regions_touched": 12, "regions_touched_by_both": 6,
         "regions_touched_by_both_without_shared_line": 2, "mean_lines_per_region": 40 / 12,
         "max_lines_per_region": 4}


def fake_outcome(mode, seed, lookups, workload="w", grant="exclusive", budget="full"):
    config = dict(DEFAULT, mode=mode, seed=seed, read_grant=grant)
    counters = {k: dict(v) if isinstance(v, dict) else v for k, v in COUNTERS.items()}
    counters["directory_demand_lookups"] = lookups
    if mode == "region":
        counters["peak_line_entries_live"], counters["peak_region_entries_live"] = 0, 3
        counters["line_directory_evictions"], counters["region_directory_evictions"] = 0, 5
    run = {"workload": workload, "seed": seed, "mode": mode, "read_grant": grant, "budget": budget,
           "budget_bits": 500, "run_id": f"{workload}.s{seed}.{budget}.{grant}.{mode}"}
    return {"run": run, "result_path": ROOT / f"runs/fake/{run['run_id']}/result.json",
            "trace": {"manifest": {"pattern": "p", "preset": {"sha256": "ab"}, "trace": {"sha256": f"cd{seed}"},
                                   "trace_statistics": STATS}},
            "result": {"backend": "model", "completed_records": 1007, "configuration": config,
                       "counters": counters, "provenance": {"full_check_every": 1000}}}


class AggregationTest(unittest.TestCase):
    def setUp(self):
        self.outcomes = [fake_outcome(mode, seed, lookups)
                         for seed in (1, 2, 3)
                         for mode, lookups in (("line", 100 * seed), ("region", 50 * seed))]
        self.rows = [cm.raw_row(o) for o in self.outcomes]
        self.summary = {(s["mode"]): s for s in cm.summarize(self.rows)}

    def test_raw_row_keeps_counters_and_details(self):
        row = self.rows[0]
        self.assertEqual((row["workload"], row["seed"], row["mode"], row["tracking_bits"],
                          row["L"], row["E"], row["budget_bits"]), ("w", 1, "line", 500, 16, "", 500))
        self.assertEqual(row["invalidated_lines.coherence"], 30)
        self.assertEqual(row["dirty_writeback_lines.cache_replacement"], 1)
        self.assertEqual(row["trace_lines_touched_by_agent_agent1"], 20)
        self.assertEqual((row["trace_sha256"], row["full_check_every"], row["backend"]), ("cd1", 1000, "model"))
        self.assertEqual(self.rows[1]["tracking_bits"], 118)
        self.assertEqual((self.rows[1]["L"], self.rows[1]["E"]), ("", 4))
        self.assertEqual(row["result_path"], "runs/fake/w.s1.full.exclusive.line/result.json")

    def test_median_min_max_per_thousand_operations(self):
        # Operations are 1,000 per run, so per-1k equals the count; seeds give 100, 200, 300.
        line = self.summary["line"]
        self.assertEqual([line[f"directory_demand_lookups_per_1k_{s}"] for s in ("median", "min", "max")],
                         [200, 100, 300])
        self.assertEqual(line["invalidated_lines.total_per_1k_median"], 36)
        self.assertEqual(line["dirty_writeback_lines.total_per_1k_median"], 10)
        self.assertEqual(line["false_invalidated_lines_per_1k_median"], 6)
        self.assertEqual(line["seeds"], 3)

    def test_ratio_to_line_uses_medians(self):
        region = self.summary["region"]
        self.assertEqual(region["directory_demand_lookups_per_1k_ratio_to_line"], 0.5)
        self.assertEqual(self.summary["line"]["directory_demand_lookups_per_1k_ratio_to_line"], 1)
        self.assertAlmostEqual(region["tracking_bits_ratio_to_line"], 118 / 500)
        # Line mode has zero region evictions, so that ratio is undefined and left blank.
        self.assertIsNone(region["region_directory_evictions_per_1k_ratio_to_line"])
        self.assertEqual(region["directory_evictions.total_per_1k_median"], 5)

    def test_peak_over_capacity_per_table(self):
        self.assertEqual(self.summary["line"]["peak_line_over_capacity_median"], 10 / 16)
        self.assertIsNone(self.summary["line"]["peak_region_over_capacity_median"])
        self.assertEqual(self.summary["region"]["peak_region_over_capacity_median"], 3 / 4)
        self.assertIsNone(self.summary["region"]["peak_line_over_capacity_median"])

    def test_groups_do_not_mix_grants_or_budgets(self):
        rows = self.rows + [cm.raw_row(fake_outcome("line", 1, 7, grant="shared", budget="half"))]
        groups = cm.summarize(rows)
        self.assertEqual(len(groups), 3)
        other = next(g for g in groups if g["budget"] == "half")
        self.assertEqual((other["seeds"], other["directory_demand_lookups_per_1k_median"]), (1, 7))

    def test_outputs(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        experiment_path = ROOT / "configs/experiments/mode-compare-tiny.yml"
        build_info = directory / "model_runner.build.json"
        build_info.write_text("{}")
        failed = {"run": fake_outcome("dual", 1, 1)["run"], "trace": {},
                  "failure": {"run_id": "w.s1.full.exclusive.dual", "stage": "execute",
                              "message": "boom", "path": "runs/fake/failure.json"}}
        args = type("Args", (), {"build_info": str(build_info), "binary": "model_runner", "jobs": 2})()
        completed, failures = cm.write_results(
            directory / "demo", experiment_path, cm.load_experiment(experiment_path),
            self.outcomes + [failed], "python scripts/compare_modes.py --experiment x", args,
            {"started": "2026-11-13T00:00:00+00:00", "wall": 1.234})
        self.assertEqual((completed, len(failures)), (6, 1))
        self.assertEqual(sorted(p.name for p in (directory / "demo").iterdir()),
                         ["experiment.yml", "raw.csv", "run-details.json", "summary.csv", "summary.md"])
        with open(directory / "demo/raw.csv", newline="") as handle:
            raw = list(csv.DictReader(handle))
        self.assertEqual(len(raw), 6)  # the failed run is not in the table
        self.assertNotIn("dual", {r["mode"] for r in raw})
        with open(directory / "demo/summary.csv", newline="") as handle:
            summary = list(csv.DictReader(handle))
        self.assertEqual([r["mode"] for r in summary], ["line", "region"])
        self.assertEqual(summary[0]["directory_demand_lookups_per_1k_median"], "200")
        markdown = (directory / "demo/summary.md").read_text()
        for expected in ("model only", "Command: `python scripts/compare_modes.py --experiment x`",
                         "## w", "Failed runs", "boom"):
            self.assertIn(expected, markdown)


if __name__ == "__main__":
    unittest.main(verbosity=2)
