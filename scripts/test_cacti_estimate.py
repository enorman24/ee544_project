#!/usr/bin/env python3
"""Tests for cacti_estimate.py. A stand-in `cacti` program runs everywhere; one test
uses the real CACTI 7 from `make cacti` and is skipped when it is not built."""

import contextlib
import io
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import cacti_estimate as ce  # noqa: E402
import compare_modes as cm  # noqa: E402
import test_latency_estimate as tle  # noqa: E402

DEFAULT = cm.read_flat_config(ROOT / "configs/default.yml")
TEMPLATE = "\n".join(f"{key} 0" for key in (
    "-size (bytes)", "-block size (bytes)", "-associativity", "-technology (u)",
    "-output/input bus width", "-tag size (b)", "-single ended read ports")) + "\n"
HEADER = ("Tech node (nm), Capacity (bytes), Number of banks, Associativity, Output width (bits), "
          "Access time (ns), Random cycle time (ns), Dynamic search energy (nJ), Dynamic read energy (nJ), "
          "Dynamic write energy (nJ), Standby leakage per bank(mW), Area (mm2), Ndwl, ")
# Reads the -size and -associativity lines and writes numbers derived from them in CACTI's
# CSV layout, so the tests can check the values flow through to the report.
FAKE_CACTI = """#!{python}
import sys
config = open(sys.argv[2]).read().splitlines()
value = lambda key: next(l.split(maxsplit=len(key.split())) [-1] for l in config if l.startswith(key))
size, assoc = int(value("-size (bytes)")), int(value("-associativity"))
if size < 64:
    print("Cache size must >=64")
    sys.exit(1)
search = "N/A" if assoc else "0.5"
open(sys.argv[2] + ".out", "w").write({header!r} + chr(10) +
    f"22, {{size}}, 1, {{assoc}}, 8, 0.1, 0.1, {{search}}, 0.002, 0.004, {{size / 100}}, {{size / 1000}}, 1," + chr(10))
"""


def result(mode, **fields):
    # Counters from the latency test's hand-built result: 1316 modeled cycles at the base
    # coefficients and 20 READ and WRITE records.
    configuration = {**DEFAULT, "mode": mode, "directory_line_entries": 64, "directory_line_ways": 4,
                     "directory_region_entries": 64, "directory_region_ways": 64, **fields}
    # Searches: line mode 100 in the line table, region mode 100 in the region table,
    # dual 100 and 120.
    none = {"demand": 0, "release": 0, "internal": 0}
    line = {"demand": 70, "release": 30, "internal": 0} if mode in ("line", "dual") else none
    region = ({"demand": 70, "release": 10, "internal": 20} if mode == "region" else
              {"demand": 70, "release": 10, "internal": 40} if mode == "dual" else none)
    return dict(tle.result(), configuration=configuration,
                model_only_counters={"directory_line_probes": line, "directory_region_probes": region})


class CactiTest(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="dgc-cacti-test-"))
        self.addCleanup(shutil.rmtree, self.directory)
        self.fake = self.directory / "fake"
        self.fake.mkdir()
        program = self.fake / "cacti"
        program.write_text(FAKE_CACTI.format(python=sys.executable, header=HEADER))
        program.chmod(0o755)
        (self.fake / "cache.cfg").write_text(TEMPLATE)

    def table(self, config, name):
        return next(t for t in cm.directory_tables(config) if t["name"] == name)

    def test_set_associative_config_by_hand(self):
        # Line table 64 entries, 4 ways: 16 sets, tag 26 - 4 = 22; other bits 1 + 2 + 2 = 5,
        # one byte; CACTI size 64 entries * 1 byte.
        text, block = ce.cacti_config(TEMPLATE, self.table(result("line")["configuration"], "line"), 22)
        self.assertEqual(block, 1)
        lines = text.splitlines()
        for expected in ("-size (bytes) 64", "-block size (bytes) 1", "-associativity 4",
                         "-technology (u) 0.022", "-output/input bus width 8", "-tag size (b) 22"):
            self.assertIn(expected, lines)
        self.assertNotIn("-search port 1", lines)

    def test_fully_associative_and_block_rounding(self):
        # Dual region table, 64 entries in one set, 16-line regions: the tag is 32 - 10 = 22 bits
        # and the other bits are 1 + 1 + 16 = 18, so three bytes.
        config = result("dual", region_lines=16)["configuration"]
        table = self.table(config, "region")
        text, block = ce.cacti_config(TEMPLATE, table, 22)
        self.assertEqual((table["sets"], block), (1, 3))
        lines = text.splitlines()
        for expected in ("-size (bytes) 192", "-associativity 0", "-tag size (b) 22", "-search port 1",
                         "-output/input bus width 24"):
            self.assertIn(expected, lines)

    def test_sectored_region_table(self):
        # Sectored entries, 64 in one set: tag 24, other bits 1 + 4 * (2 + 1) = 13, so two bytes.
        table = self.table(result("region", region_entry="sectored")["configuration"], "region")
        text, block = ce.cacti_config(TEMPLATE, table, 22)
        self.assertEqual((table["tag_bits"], table["other_bits"], block), (24, 13, 2))
        self.assertIn("-size (bytes) 128", text.splitlines())

    def test_dual_pool_is_one_array(self):
        # docs/metrics.md, Dual variant storage: 16 slots in 4-way sets (4 sets), tag T'_L = 26 - 2 = 24,
        # slot 2 + max(24 + 2 + 2, 22 + 1 + 4) = 30, so 6 other bits, one byte.
        config = result("dual", dual_pool_entries=16, dual_pool_ways=4)["configuration"]
        self.assertEqual([t["name"] for t in cm.directory_tables(config)], ["pool"])
        table = self.table(config, "pool")
        text, block = ce.cacti_config(TEMPLATE, table, 22)
        self.assertEqual((table["sets"], table["tag_bits"], table["other_bits"], block), (4, 24, 6, 1))
        self.assertIn("-associativity 4", text.splitlines())

    def test_missing_template_line(self):
        with self.assertRaises(ValueError):
            ce.substitute("-size (bytes) 1\n", "-block size (bytes)", 1)

    def test_energy_by_hand(self):
        # Fake CACTI: read 0.002 nJ, write 0.004 nJ, leakage 3 mW. 100 searches, 1 update each:
        # 100 * 0.002 + 100 * 0.004 = 0.6 nJ; with 0.5 updates per search 0.4 nJ.
        # Leakage over 1316 ns: 3 mW * 1316 ns = 3948 pJ = 3.948 nJ.
        row = {"Dynamic read energy (nJ)": "0.002", "Dynamic write energy (nJ)": "0.004",
               "Dynamic search energy (nJ)": "N/A", "Standby leakage per bank(mW)": "3",
               "Area (mm2)": "0.1"}
        line = result("line")
        table = self.table(line["configuration"], "line")
        model_only = line["model_only_counters"]
        estimate = ce.estimate_table(table, row, model_only, 1, 1316)
        self.assertAlmostEqual(estimate["dynamic_nj"], 0.6)
        self.assertAlmostEqual(estimate["leakage_nj"], 3.948)
        self.assertAlmostEqual(ce.estimate_table(table, row, model_only, 0.5, 1316)["dynamic_nj"], 0.4)

    def test_search_sources(self):
        # Each table sums its own counter's three classes; the pool is one array read by both.
        model_only = {"directory_line_probes": {"demand": 5, "release": 2, "internal": 1},
                      "directory_region_probes": {"demand": 5, "release": 1, "internal": 3}}
        dual = result("dual")["configuration"]
        self.assertEqual(ce.searches(self.table(dual, "line"), model_only), 8)
        self.assertEqual(ce.searches(self.table(dual, "region"), model_only), 9)
        pool = dict(dual, dual_pool_entries=16, dual_pool_ways=4)
        self.assertEqual(ce.searches(self.table(pool, "pool"), model_only), 17)

    def run_main(self, *modes):
        paths = []
        for mode in modes:
            (self.directory / mode).mkdir()
            paths.append(self.directory / mode / "result.json")
            paths[-1].write_text(json.dumps(result(mode)))
        out = self.directory / "out.md"
        code = ce.main(["--cacti-dir", str(self.fake), "--out", str(out), *map(str, paths)])
        return code, out.read_text() if out.exists() else ""

    def test_report_with_stand_in_cacti(self):
        code, text = self.run_main("line", "region")
        self.assertEqual(code, 0)
        for expected in ("CACTI estimate, not synthesized area", "no tag-only directory array",
                         "native file for this node", "tracking_bits 1728", "## line (line)",
                         "Updates per search: 1.0 (assumed)", "assumed 1.0 GHz clock",
                         "Agent-side tables", "reported apart from dynamic energy",
                         # line table: 64 bytes -> area 0.064, read/write 0.002/0.004, leakage
                         # 0.64 mW; 100 searches: 100 * 0.002 + 100 * 0.004 = 0.6 nJ; leakage
                         # 0.64 mW * 1316 ns = 0.8422 nJ
                         "| line | 64 | 4 | 16 | 22 | 1 | 0.064 | 0.002 | 0.004 |  | 0.64 | 100 | 100 | 0.6 "
                         "| 0.8422 |",
                         "Modeled trace time 1316 cycles, 1316 ns. 20 READ and WRITE records.",
                         # per 1,000 records: 0.6 * 50 = 30, 0.8422 * 50 = 42.11, total 72.11
                         "| dynamic | 0.6 | 30 |", "| leakage | 0.8422 | 42.11 |", "| total | 1.442 | 72.11 |",
                         # region table, one set: search energy shown
                         "| region | 64 | 64 | 1 | 24 | 1 | 0.064 | 0.002 | 0.004 | 0.5 |", "tracking_bits 1856"):
            self.assertIn(expected, text)
        self.assertNotIn("lookup", text)

    def test_dual_tables_use_their_own_searches(self):
        code, text = self.run_main("dual")
        self.assertEqual(code, 0)
        # Line table 100 searches, region table 120, each with one update per search.
        self.assertIn("| 100 | 100 | 0.6 |", text)
        self.assertIn("| 120 | 120 | 0.72 |", text)

    def test_clock_and_updates_settings(self):
        (self.directory / "line").mkdir()
        path = self.directory / "line/result.json"
        path.write_text(json.dumps(result("line")))
        out = self.directory / "out.md"
        code = ce.main(["--cacti-dir", str(self.fake), "--out", str(out), "--clock-ghz", "2",
                        "--updates-per-search", "0", str(path)])
        self.assertEqual(code, 0)
        text = out.read_text()
        # 1316 cycles at 2 GHz is 658 ns, so half the leakage; no updates, so reads only.
        self.assertIn("| 100 | 0 | 0.2 | 0.4211 |", text)
        self.assertIn("Modeled trace time 1316 cycles, 658 ns.", text)

    def test_result_without_search_counters_refused(self):
        rtl = result("line")
        del rtl["model_only_counters"]
        (self.directory / "rtl").mkdir()
        path = self.directory / "rtl/result.json"
        path.write_text(json.dumps(rtl))
        self.assertEqual(ce.main(["--cacti-dir", str(self.fake), str(path)]), 1)

    def test_mode_switching_result_refused(self):
        # Decision 0025 row 8: one array in three layouts has no table for CACTI to model.
        switched = result("line", mode_switch_window=2, mode_schedule="lr", switch_dual_line_entries=32,
                          switch_dual_region_entries=32)
        (self.directory / "switched").mkdir()
        path = self.directory / "switched/result.json"
        path.write_text(json.dumps(switched))
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors):
            self.assertEqual(ce.main(["--cacti-dir", str(self.fake), str(path)]), 1)
        self.assertIn("mode_switch_window above 0", errors.getvalue())

    def test_software_has_no_tables(self):
        code, text = self.run_main("software", "line")
        self.assertEqual(code, 0)
        self.assertIn("## software (software)\n\nMode software; tracking_bits 0.\n\n"
                      "Software mode has no directory tables; area_ratio_to_line_x1 0.\n\n## line (line)", text)

    def test_area_ratio_to_line_x1(self):
        # 64 + 64 cached lines, so line mode at x1 has 128 entries in 4-way sets, one byte each:
        # stand-in area 0.128 mm2. The 64-entry line table's 0.064 is half of it; the dual
        # tables' 0.064 + 0.064 equal it.
        caches = {"cpu_cache_lines": 64, "accel_cache_lines": 64}
        self.assertEqual((ce.line_x1_table(result("region", **caches)["configuration"])["entries"],
                          ce.line_x1_table(result("region", **caches)["configuration"])["ways"]), (128, 4))
        for mode, expected in (("line", "area_ratio_to_line_x1 0.5: total area over line mode's table at budget "
                                        "factor 1 (128 entries, 4 ways, 0.128 mm2)."),
                               ("dual", "area_ratio_to_line_x1 1:")):
            (self.directory / f"large-{mode}").mkdir()
            path = self.directory / f"large-{mode}" / "result.json"
            path.write_text(json.dumps(result(mode, **caches)))
            out = self.directory / "out.md"
            self.assertEqual(ce.main(["--cacti-dir", str(self.fake), "--out", str(out), str(path)]), 0)
            self.assertIn(expected, out.read_text())
        # A fully associative line table stays one: x1 is every cached line, ways equal to entries.
        table = ce.line_x1_table(result("line", directory_line_entries=16, directory_line_ways=16)["configuration"])
        self.assertEqual((table["entries"], table["ways"], table["sets"]), (16, 16, 1))
        # The default caches give a 16-byte table, below the stand-in CACTI's 64: the ratio is blank.
        code, text = self.run_main("line")
        self.assertEqual(code, 0)
        self.assertIn("area_ratio_to_line_x1 blank: line mode's table at budget factor 1 (16 entries): "
                      "CACTI failed: Cache size must >=64.", text)

    def test_cacti_failure_is_reported_not_raised(self):
        tiny = result("line", directory_line_entries=4, directory_line_ways=4)
        (self.directory / "tiny").mkdir()
        path = self.directory / "tiny/result.json"
        path.write_text(json.dumps(tiny))
        out = self.directory / "out.md"
        code = ce.main(["--cacti-dir", str(self.fake), "--out", str(out), str(path)])
        self.assertEqual(code, 1)
        text = out.read_text()
        self.assertIn("CACTI failed: Cache size must >=64", text)
        self.assertNotIn("**total**", text)

    def test_missing_cacti(self):
        self.assertEqual(ce.main(["--cacti-dir", str(self.directory / "none"), "x.json"]), 1)

    @unittest.skipUnless((ce.CACTI_DIR / "cacti").is_file(), "CACTI 7 not built (make cacti)")
    def test_real_cacti_22nm(self):
        config = dict(result("line")["configuration"], directory_line_entries=4096, directory_line_ways=16)
        table = self.table(config, "line")
        text, _ = ce.cacti_config((ce.CACTI_DIR / "cache.cfg").read_text(), table, 22)
        row = ce.run_cacti(ce.CACTI_DIR, text, "line")
        self.assertEqual(row["Tech node (nm)"], "22")
        for column in ("Area (mm2)", "Dynamic read energy (nJ)", "Dynamic write energy (nJ)",
                       "Standby leakage per bank(mW)"):
            self.assertGreater(float(row[column]), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
