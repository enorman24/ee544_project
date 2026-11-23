#!/usr/bin/env python3
"""Tests for compare_modes.py: storage bits, budget selection, expansion, aggregation.

Run by `make model-test`. Aggregation uses a fake result set, so no model run is
needed; `make compare` with the tiny experiment is the end-to-end check.
"""

import contextlib
import csv
import io
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import compare_modes as cm  # noqa: E402

DEFAULT = cm.read_flat_config(ROOT / "configs/default.yml")
SMALL = cm.read_flat_config(ROOT / "configs/workloads/workloads-small.yml")
FLAT_LINE = re.compile(r"^(#.*|[a-z0-9_]+: ([0-9]+|[a-z][a-z0-9_]*))$")


class TrackingBitsTest(unittest.TestCase):
    def test_metrics_example(self):
        # docs/metrics.md, one set per table, by hand: line 16 * (1 + 26 + 2 + 2) = 496,
        # region 4 * (1 + 24 + 2 + 2) = 116, dual 496 + 4 * (1 + 24 + 1 + 4) = 616.
        self.assertEqual([cm.tracking_bits(dict(DEFAULT, mode=m)) for m in cm.MODES],
                         [496, 116, 616])

    def test_inactive_table_costs_nothing(self):
        for field, mode in (("directory_region_entries", "line"), ("directory_line_entries", "region")):
            for entries in (1, 9, 1000):
                with self.subTest(field=field, entries=entries):
                    self.assertEqual(cm.tracking_bits(dict(
                        DEFAULT, mode=mode, **{field: entries, field.replace("entries", "ways"): entries})),
                        cm.tracking_bits(dict(DEFAULT, mode=mode)))

    def test_no_replacement_bits(self):
        # One entry costs its entry bits only: no round-robin pointer.
        one = dict(DEFAULT, mode="line", directory_line_entries=1, directory_line_ways=1)
        self.assertEqual(cm.tracking_bits(one), 31)
        for entries in (2, 8, 129):
            config = dict(DEFAULT, mode="line", directory_line_entries=entries, directory_line_ways=entries)
            self.assertEqual(cm.tracking_bits(config), 31 * entries)

    def test_sets_shorten_the_tag(self):
        # 16 entries, 4 ways: 4 sets, tag 26 - 2 = 24, so 16 * (1 + 24 + 2 + 2) = 464.
        config = dict(DEFAULT, mode="line", directory_line_ways=4)
        self.assertEqual(cm.tracking_bits(config), 464)
        # Region mode, 4 entries in 2 ways: 2 sets, tag 24 - 1 = 23, so 4 * (1 + 23 + 2 + 2) = 112.
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="region", directory_region_ways=2)), 112)
        # Three sets use floor(log2 3) = 1 index bit.
        self.assertEqual(cm.stored_tag_bits(26, 3), 25)
        self.assertEqual(cm.stored_tag_bits(26, 4), 24)

    def test_pointer_bits_still_used_for_owner(self):
        self.assertEqual([cm.pointer_bits(n) for n in (1, 2, 3, 128, 129)], [0, 1, 2, 7, 8])

    def test_software_has_no_tracking_bits(self):
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="software")), 0)
        with self.assertRaises(ValueError):
            cm.directory_tables(dict(DEFAULT, mode="software"))

    def test_bad_tables(self):
        with self.assertRaises(ValueError):
            cm.tracking_bits(dict(DEFAULT, mode="line", directory_line_ways=5))
        with self.assertRaises(ValueError):
            cm.stored_tag_bits(3, 16)


class BudgetTest(unittest.TestCase):
    def capacities(self, base, mode, line_entries):
        budget, config = cm.budget_capacities(base, mode, line_entries)
        return budget, config["directory_line_entries"], config["directory_region_entries"], config

    def test_plan_example(self):
        # Fully associative base, workloads-small, L = 128. By hand: budget 128 * 31 = 3968;
        # region slot 29 bits gives 136 entries (3944); dual halves are 1984, so
        # 1984 / 31 = 64 line entries and 1984 / 30 = 66 region entries (1980).
        for mode, bits, line, region in (("line", 3968, 128, 32), ("region", 3944, 128, 136),
                                         ("dual", 3964, 64, 66)):
            with self.subTest(mode=mode):
                budget, l, e, config = self.capacities(SMALL, mode, 128)
                self.assertEqual((budget, cm.tracking_bits(config)), (3968, bits))
                # Inactive fields keep the base value.
                self.assertEqual((l, e), (line if mode != "region" else SMALL["directory_line_entries"],
                                          region if mode != "line" else SMALL["directory_region_entries"]))
                for table in cm.directory_tables(config):  # fully associative: one set
                    self.assertEqual(table["sets"], 1)

    def test_set_associative_by_hand(self):
        # Line 4 ways, region 2 ways, L = 16 (4 sets, tag 24): budget 16 * 29 = 464.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2)
        # Region mode: bits(S) = 2S * (29 - floor(log2 S)); S = 8 costs 416, S = 9 costs 468.
        budget, config = cm.budget_capacities(base, "region", 16)
        self.assertEqual((budget, config["directory_region_entries"], config["directory_region_ways"],
                          cm.tracking_bits(config)), (464, 16, 2, 416))
        # Dual halves are 232: line 4 ways, S = 1 costs 124 and S = 2 costs 240;
        # region slot 1 + 1 + 4 = 6 + 24 tag, 2 ways, S = 4 costs 8 * 28 = 224 and S = 5 costs 280.
        _, config = cm.budget_capacities(base, "dual", 16)
        self.assertEqual((config["directory_line_entries"], config["directory_line_ways"],
                          config["directory_region_entries"], config["directory_region_ways"]),
                         (4, 4, 8, 2))
        self.assertEqual(cm.tracking_bits(config), 124 + 224)
        _, config = cm.budget_capacities(base, "line", 16)
        self.assertEqual((config["directory_line_entries"], cm.tracking_bits(config)), (16, 464))
        with self.assertRaises(ValueError):
            cm.budget_capacities(base, "line", 18)

    def test_largest_whole_sets_across_a_power_of_two(self):
        # One way, unit tag 26, 5 other bits: S = 31 costs 31 * 27 = 837 but S = 32 costs
        # 32 * 26 = 832, so a budget of 835 selects 32 sets, which bisection would miss.
        self.assertEqual(cm.largest_table(26, 5, 1, 835), (32, 1))
        self.assertEqual(cm.largest_table(26, 5, 1, 836), (32, 1))
        self.assertEqual(cm.largest_table(26, 5, 1, 831), (30, 1))  # 30 * 27 = 810; 31 * 27 = 837
        self.assertEqual(cm.largest_table(26, 5, None, 835), (26, 26))  # 835 // 31

    def test_chosen_capacity_is_largest_that_fits(self):
        bases = (DEFAULT, SMALL, dict(SMALL, directory_line_ways=8, directory_region_ways=4))
        for base in bases:
            for line_entries in (base["cpu_cache_lines"], 2 * base["cpu_cache_lines"]):
                for mode in ("region", "dual"):
                    budget, _, _, config = self.capacities(base, mode, line_entries)
                    limit = budget // 2 if mode == "dual" else budget
                    for table in cm.directory_tables(config):
                        cost = table["entries"] * (table["tag_bits"] + table["other_bits"])
                        with self.subTest(base=base["directory_line_ways"], line_entries=line_entries,
                                          mode=mode, table=table["name"]):
                            self.assertLessEqual(cost, limit)
                            # Every larger whole-set count overshoots, within one set of the budget.
                            for more in range(1, 40):
                                larger = dict(config, **{
                                    f"directory_{table['name']}_entries": table["entries"] + more * table["ways"]})
                                if base[f"directory_{table['name']}_ways"] == base[f"directory_{table['name']}_entries"]:
                                    larger[f"directory_{table['name']}_ways"] = table["entries"] + more
                                    larger[f"directory_{table['name']}_entries"] = table["entries"] + more
                                bigger = [t for t in cm.directory_tables(larger) if t["name"] == table["name"]][0]
                                self.assertGreater(bigger["entries"] * (bigger["tag_bits"] + bigger["other_bits"]),
                                                   limit)
                    self.assertLessEqual(cm.tracking_bits(config), budget)

    def test_budget_too_small(self):
        with self.assertRaises(ValueError):
            cm.largest_table(26, 6, None, 10)
        with self.assertRaises(ValueError):
            cm.largest_table(26, 6, 4, 100)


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
            for field in ("memory_bytes", "line_bytes", "region_lines", "cpu_cache_lines"):
                self.assertEqual(run["config"][field], DEFAULT[field])
            # Tables stay fully associative, so the C++ parser accepts every config.
            self.assertEqual(run["config"]["directory_line_ways"], run["config"]["directory_line_entries"])
            self.assertEqual(run["config"]["directory_region_ways"],
                             run["config"]["directory_region_entries"])

    def test_budgets_follow_line_mode(self):
        by_budget = {(r["budget"], r["mode"]): r for r in cm.expand(self.experiment(), DEFAULT)}
        self.assertEqual(by_budget["full", "line"]["config"]["directory_line_entries"], 16)
        self.assertEqual(by_budget["half", "line"]["config"]["directory_line_entries"], 8)
        self.assertEqual(by_budget["full", "line"]["budget_bits"], 496)
        for budget in ("full", "half"):
            self.assertEqual(by_budget[budget, "region"]["budget_bits"],
                             by_budget[budget, "line"]["budget_bits"])
            self.assertEqual(cm.tracking_bits(by_budget[budget, "line"]["config"]),
                             by_budget[budget, "line"]["budget_bits"])

    def test_flat_config_text_is_flat_subset(self):
        run = cm.expand(self.experiment(), DEFAULT)[1]
        lines = cm.flat_config_text(run).splitlines()
        self.assertTrue(all(FLAT_LINE.match(line) for line in lines), lines)
        self.assertEqual(len([l for l in lines if not l.startswith("#")]), 19)
        self.assertEqual(cm.yaml.safe_load(cm.flat_config_text(run)), run["config"])

    def test_experiment_files_load(self):
        for name in ("mode-compare", "mode-compare-tiny"):
            experiment = cm.load_experiment(ROOT / f"configs/experiments/{name}.yml")
            base = cm.read_flat_config(ROOT / experiment["base_config"])
            runs = cm.expand(experiment, base)
            self.assertEqual(len(runs), len(experiment["workloads"]) * len(experiment["seeds"]) * 12)
        full = cm.load_experiment(ROOT / "configs/experiments/mode-compare.yml")
        self.assertEqual(len(cm.expand(full, SMALL)), 324)
        cxl = cm.load_experiment(ROOT / "configs/experiments/cxl-cache.yml")
        self.assertTrue(cxl["cxl_traffic"])
        self.assertEqual({r["mode"] for r in cm.expand(cxl, SMALL)}, {"line", "dual"})

    def test_rejects_bad_experiments(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        good = (ROOT / "configs/experiments/mode-compare-tiny.yml").read_text()
        for name, text in (("unknown key", good + "extra: 1\n"),
                           ("bad CXL flag", good + "cxl_traffic: 1\n"),
                           ("CXL with region mode", good + "cxl_traffic: true\n"),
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
           "budget_bits": 496, "run_id": f"{workload}.s{seed}.{budget}.{grant}.{mode}"}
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

    def test_cxl_traffic_is_aggregated_by_cause_and_direction(self):
        rows = []
        for mode, replacement_snoops in (("line", 6), ("dual", 2)):
            outcome = fake_outcome(mode, 1, 100)
            events = {op: dict.fromkeys(cm.CAUSES, 0) for op in ("GetS", "GetM", "ProbeS", "ProbeI")}
            events["GetS"]["coherence"] = 10
            events["ProbeS"]["coherence"] = 1
            events["ProbeI"]["directory_replacement"] = replacement_snoops - 1
            events["ProbeI"]["split_replacement"] = 1
            outcome["result"]["cxl_traffic"] = {
                "events_by_opcode": events, "host_to_device_payload_bytes": 640,
                "device_to_host_payload_bytes": 128,
            }
            rows.append(cm.raw_row(outcome))

        line, dual = cm.summarize(rows)
        self.assertEqual(line["cxl_traffic.requests_per_1k_median"], 10)
        self.assertEqual(line["cxl_traffic.snoops_per_1k_median"], 7)
        self.assertEqual(dual["cxl_traffic.replacement_snoops_per_1k_median"], 2)
        self.assertAlmostEqual(dual["cxl_traffic.replacement_snoops_per_1k_ratio_to_line"], 1 / 3)
        self.assertEqual(dual["cxl_traffic.device_to_host_payload_bytes_per_1k_median"], 128)
        self.assertIn("replacement snoops", cm.summary_markdown("cxl", "cmd", rows, [line, dual], []))

    def test_raw_row_keeps_counters_and_details(self):
        row = self.rows[0]
        self.assertEqual((row["workload"], row["seed"], row["mode"], row["tracking_bits"],
                          row["L"], row["E"], row["budget_bits"]), ("w", 1, "line", 496, 16, "", 496))
        self.assertEqual(row["invalidated_lines.coherence"], 30)
        self.assertEqual(row["dirty_writeback_lines.cache_replacement"], 1)
        self.assertEqual(row["trace_lines_touched_by_agent_agent1"], 20)
        self.assertEqual((row["trace_sha256"], row["full_check_every"], row["backend"]), ("cd1", 1000, "model"))
        self.assertEqual(self.rows[1]["tracking_bits"], 116)
        self.assertEqual((self.rows[1]["L"], self.rows[1]["E"]), ("", 4))
        self.assertEqual(row["result_path"], "runs/fake/w.s1.full.exclusive.line/result.json")

    def test_raw_row_flattens_v4_counters(self):
        counters = dict(COUNTERS, forwarded_lines=1, permission_only_grants=2, silent_evictions=3,
                        empty_probe_targets=4,
                        traffic_by_opcode={"GetS": {"coherence": {"messages": 5, "control_bytes": 40,
                                                                  "payload_bytes": 0, "logical_bytes": 40},
                                                    "software": {"messages": 0, "control_bytes": 0,
                                                                 "payload_bytes": 0, "logical_bytes": 0}}},
                        traffic_by_link={"cache_to_directory": {"messages": 5, "control_bytes": 40,
                                                                "payload_bytes": 0, "logical_bytes": 40}})
        flat = cm.flatten_counters(counters)
        self.assertEqual(flat["silent_evictions"], 3)
        self.assertEqual(flat["invalidated_lines.coherence"], 30)
        self.assertEqual(flat["traffic_by_opcode.GetS.coherence.control_bytes"], 40)
        self.assertEqual(flat["traffic_by_opcode.GetS.software.messages"], 0)
        self.assertEqual(flat["traffic_by_link.cache_to_directory.logical_bytes"], 40)
        self.assertFalse(any(isinstance(v, dict) for v in flat.values()))
        outcome = fake_outcome("line", 1, 100)
        outcome["result"]["counters"] = counters
        self.assertEqual(cm.raw_row(outcome)["traffic_by_link.cache_to_directory.messages"], 5)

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
        self.assertAlmostEqual(region["tracking_bits_ratio_to_line"], 116 / 496)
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


class JobsTest(unittest.TestCase):
    def test_jobs_take_1_to_8(self):
        # parse_args rejects these before anything is read or run.
        for jobs in ("0", "9", "32"):
            with self.subTest(jobs=jobs), self.assertRaises(SystemExit) as stopped, \
                    contextlib.redirect_stderr(io.StringIO()) as stderr:
                cm.main(["--experiment", "x", "--binary", "x", "--build-info", "x", "--jobs", jobs])
            self.assertEqual(stopped.exception.code, 2)
            self.assertIn("--jobs takes 1 to 8", stderr.getvalue())

    def test_pins_like_the_regression(self):
        # In a child, so this process keeps its CPUs and priority; the experiment
        # file is missing, so it stops right after pinning.
        code = ("import os, sys; sys.path.insert(0, 'scripts'); import compare_modes\n"
                "try:\n    compare_modes.main(['--experiment', '/nonexistent.yml', '--binary', 'x', "
                "'--build-info', 'x'])\nexcept OSError:\n    pass\n"
                "print(len(os.sched_getaffinity(0)), os.nice(0))")
        result = subprocess.run([sys.executable, "-c", code], cwd=ROOT, capture_output=True, text=True,
                                check=True)
        cpus, nice = map(int, result.stdout.split())
        self.assertLessEqual(cpus, 8)
        self.assertGreaterEqual(nice, 10)


if __name__ == "__main__":
    unittest.main(verbosity=2)
