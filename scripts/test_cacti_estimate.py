#!/usr/bin/env python3
"""Tests for cacti_estimate.py. A stand-in `cacti` program runs everywhere; one test
uses the real CACTI 7 from `make cacti` and is skipped when it is not built."""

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
    configuration = {**DEFAULT, "mode": mode, "directory_line_entries": 64, "directory_line_ways": 4,
                     "directory_region_entries": 64, "directory_region_ways": 64, **fields}
    return {"configuration": configuration,
            "counters": {"directory_demand_lookups": 70, "directory_release_lookups": 30}}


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

    def test_dynamic_energy_by_hand(self):
        # Fake CACTI: read 0.002 nJ, write 0.004 nJ. 100 lookups, 1 update each:
        # 100 * 0.002 + 100 * 0.004 = 0.6 nJ; with 0.5 updates per lookup 0.4 nJ.
        row = {"Dynamic read energy (nJ)": "0.002", "Dynamic write energy (nJ)": "0.004",
               "Dynamic search energy (nJ)": "N/A", "Standby leakage per bank(mW)": "3",
               "Area (mm2)": "0.1"}
        config = result("line")["configuration"]
        table = self.table(config, "line")
        counters = result("line")["counters"]
        self.assertAlmostEqual(ce.estimate_table(table, row, counters, 1)["dynamic_nj"], 0.6)
        self.assertAlmostEqual(ce.estimate_table(table, row, counters, 0.5)["dynamic_nj"], 0.4)

    def test_lookup_sources(self):
        table = self.table(result("dual")["configuration"], "region")
        # Dual mode: demand + release lookups, an upper bound.
        self.assertEqual(ce.lookups(table, {"directory_demand_lookups": 1, "directory_release_lookups": 1}), 2)
        region = self.table(result("region")["configuration"], "region")
        self.assertEqual(ce.lookups(region, {"directory_demand_lookups": 5, "directory_release_lookups": 2}), 7)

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
                         # line table: 64 bytes -> area 0.064, read/write 0.002/0.004, 100 lookups:
                         # 100 * 0.002 + 100 * 0.004 = 0.6
                         "| line | 64 | 4 | 16 | 22 | 1 | 0.064 | 0.002 | 0.004 |  | 0.64 | 100 | 100 | 0.6 |",
                         # region table, one set: search energy shown
                         "| region | 64 | 64 | 1 | 24 | 1 | 0.064 | 0.002 | 0.004 | 0.5 |", "tracking_bits 1856"):
            self.assertIn(expected, text)

    def test_dual_report_labels_the_lookup_assumption(self):
        code, text = self.run_main("dual")
        self.assertEqual(code, 0)
        self.assertIn("upper bound", text)
        # Both dual tables get 100 lookups (70 demand + 30 release).
        self.assertEqual(text.count("| 100 | 100 |"), 2)

    def test_software_has_no_tables(self):
        code, text = self.run_main("software", "line")
        self.assertEqual(code, 0)
        self.assertIn("## software (software)\n\nMode software; tracking_bits 0.\n\n"
                      "Software mode has no directory tables.\n\n## line (line)", text)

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
