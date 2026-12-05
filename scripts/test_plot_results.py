#!/usr/bin/env python3
"""Tests for plot_results.py on a tiny fake summary.csv (no model run).

Run by `make model-test`.
"""

import csv
import io
import contextlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import plot_results as pr  # noqa: E402

FIGURES = ["misses-vs-budget", "smallest-sufficient-budget", "miss-causes",
           "bypass-eligible-share", "tracking-bits", "storage-vs-misses"]
COLUMNS = (["workload", "pattern", "mode", "read_grant", "budget", "region_lines", "budget_factor",
            "tracking_bits", "bypass_table_bits", "smallest_sufficient_budget"]
           + [f"coherence_caused_misses_per_1k_{s}" for s in ("median", "min", "max", "ci95_low", "ci95_high")]
           + [f"bypass_eligible_share_{s}" for s in ("median", "min", "max")]
           + ["data_miss_causes.cold_per_1k_median", "data_miss_causes.coherence_per_1k_median",
              "permission_miss_causes.shared_grant_per_1k_median"])


def fake_rows():
    rows = []
    for workload in ("w1", "w2"):
        for mode in ("line", "region", "dual"):
            for budget, factor in (("x2", 2), ("x1", 1), ("x0.5", 0.5)):
                misses = 10 * (3 - factor if factor < 2 else 0)
                rows.append(dict(workload=workload, pattern="p", mode=mode, read_grant="exclusive", budget=budget,
                                 budget_factor=factor, tracking_bits=100 * factor, bypass_table_bits=0,
                                 smallest_sufficient_budget="x2" if mode == "line" else "",
                                 coherence_caused_misses_per_1k_median=misses,
                                 coherence_caused_misses_per_1k_min=misses,
                                 coherence_caused_misses_per_1k_max=misses + 1,
                                 coherence_caused_misses_per_1k_ci95_low=misses,
                                 coherence_caused_misses_per_1k_ci95_high=misses + 0.5,
                                 bypass_eligible_share_median=0.5, bypass_eligible_share_min=0.4,
                                 bypass_eligible_share_max=0.6,
                                 **{"data_miss_causes.cold_per_1k_median": 3,
                                    "data_miss_causes.coherence_per_1k_median": misses,
                                    "permission_miss_causes.shared_grant_per_1k_median": 1}))
        rows.append(dict(workload=workload, pattern="p", mode="software", read_grant="", budget="",
                         budget_factor="", tracking_bits=0, bypass_table_bits=0, smallest_sufficient_budget="",
                         coherence_caused_misses_per_1k_median=5))
        # Broadcast has a read grant but no budget, like software no bits.
        rows.append(dict(workload=workload, pattern="p", mode="broadcast", read_grant="exclusive", budget="",
                         budget_factor="", tracking_bits=0, bypass_table_bits=0, smallest_sufficient_budget="",
                         coherence_caused_misses_per_1k_median=4))
    return rows


def sized_rows():
    """fake_rows with region and dual at region sizes 4 and 8, line, software and broadcast once."""
    rows = []
    for row in fake_rows():
        if row["mode"] in ("region", "dual"):
            rows += [dict(row, region_lines=size, tracking_bits=row["tracking_bits"] - size) for size in (4, 8)]
        else:
            rows.append(dict(row, region_lines=""))
    return rows


def write_summary(folder, drop=(), rows=None):
    columns = [c for c in COLUMNS if c not in drop]
    with open(folder / "summary.csv", "w", newline="") as handle:
        writer = csv.DictWriter(handle, columns, restval="", extrasaction="ignore")
        writer.writeheader()
        writer.writerows(fake_rows() if rows is None else rows)


def as_text(rows):
    """Rows as csv.DictReader gives them: every value text, blanks empty."""
    return [{c: "" if r.get(c, "") is None else str(r.get(c, "")) for c in COLUMNS} for r in rows]


def run_main(*args):
    sys.argv = ["plot_results.py", *map(str, args)]
    with contextlib.redirect_stdout(io.StringIO()):
        pr.main()


class PlotResultsTest(unittest.TestCase):
    def test_writes_every_figure(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder)
            run_main(folder, "--svg")
            for name in FIGURES:
                for suffix in ("png", "svg"):
                    path = folder / "plots" / f"{name}.{suffix}"
                    self.assertTrue(path.is_file() and path.stat().st_size > 0, path)

    def test_missing_column_is_named(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_summary(Path(tmp), drop=("bypass_eligible_share_max",))
            with self.assertRaisesRegex(ValueError, "bypass_eligible_share_max"):
                pr.read_summary(Path(tmp) / "summary.csv")

    def test_no_cause_columns_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_summary(Path(tmp), drop=[c for c in COLUMNS if "miss_causes" in c])
            with self.assertRaisesRegex(ValueError, "miss_causes"):
                pr.read_summary(Path(tmp) / "summary.csv")

    def test_main_exits_with_message_on_missing_column(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_summary(Path(tmp), drop=("tracking_bits",))
            with self.assertRaisesRegex(SystemExit, "tracking_bits"):
                run_main(tmp)

    def test_label_follows_the_synthetic_column(self):
        rows = fake_rows()
        self.assertEqual(pr.data_label(rows), pr.SYNTHETIC_LABEL)  # no column: synthetic
        for row in rows:
            row["synthetic"] = "False" if row["workload"] == "w2" else "True"
        self.assertIn("except the real-program traces w2", pr.data_label(rows))
        for row in rows:
            row["synthetic"] = "False"
        self.assertTrue(pr.data_label(rows).startswith("Real-program traces, model only"))

    def test_family_figures_follow_the_summary_modes(self):
        rows = fake_rows()
        self.assertEqual(pr.family_modes(pr.FAMILIES[0], rows),
                         (["line", "region", "dual", "software", "broadcast"], True))
        self.assertEqual(pr.family_modes(pr.FAMILIES[2], rows), (["dual"], False))  # no bypass rows
        extra = [dict(row, mode=mode) for row in rows if row["mode"] == "dual"
                 for mode in ("dual_bypass", "dual_bypass_charged", "dual_line75", "dual_line25")]
        rows += extra
        pr.check_modes(rows)
        bypass = next(f for f in pr.FAMILIES if f[0].endswith("owner-bypass"))
        variants = next(f for f in pr.FAMILIES if f[0].endswith("variants"))
        self.assertEqual(pr.family_modes(bypass, rows),
                         (["dual", "dual_bypass_charged", "dual_bypass"], True))  # charged leads
        self.assertEqual(pr.family_modes(variants, rows),
                         (["dual", "dual_line25", "dual_line75"], True))
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder)
            run_main(folder)
            names = sorted(p.name for p in (folder / "plots").glob("misses-vs-budget*"))
            self.assertEqual(names, ["misses-vs-budget.png"])  # families without rows draw nothing

    def test_family_figures_are_written(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder)
            with open(folder / "summary.csv", newline="") as handle:
                rows = list(csv.DictReader(handle))
            extra = [dict(r, mode=m) for r in rows if r["mode"] in ("dual", "region")
                     for m in {"dual": ("dual_bypass", "dual_merge"), "region": ("region_sectored",)}[r["mode"]]]
            with open(folder / "summary.csv", "w", newline="") as handle:
                writer = csv.DictWriter(handle, list(rows[0]))
                writer.writeheader()
                writer.writerows(rows + extra)
            run_main(folder)
            names = sorted(p.stem for p in (folder / "plots").glob("misses-vs-budget*.png"))
            self.assertEqual(names, ["misses-vs-budget", "misses-vs-budget-owner-bypass",
                                     "misses-vs-budget-sectored", "misses-vs-budget-variants"])

    def test_every_compare_mode_is_drawn(self):
        rows = fake_rows()
        added = ["region_buffer", "region_buffer_charged", "region_fill", "dual_fill", "line_hidden", "dual_hidden"]
        added += [f"dual_bypass{kind}{charged}" for kind in ("", "_resync", "_split", "_resync_split")
                  for charged in ("", "_charged")]
        added += [f"dual_bypass_bloom{m}{charged}" for m in (1024, 65536) for charged in ("", "_charged")]
        added += ["dual_pool", "dual_pool_merge", "dual_pool_hash", "dual_pool_merge_hash", "dual_region_probe",
                  "dual_pool_region_probe", "dual_pool_merge_region_probe"]
        added += ["dual_fewest_lines", "dual_pool_fewest_lines", "region_sectored_fewest_lines"]
        added += ["dual_role", "dual_pool_role"]
        rows +=[dict(row, mode=mode, bypass_table_bits=7) for mode in added for row in fake_rows()
                 if row["mode"] == ("line" if mode == "line_hidden" else "region" if mode.startswith("region") else "dual")]
        pr.check_modes(rows)
        names = {"misses-vs-budget-region-buffer": ["region", "region_buffer_charged", "region_buffer"],
                 "misses-vs-budget-region-fill": ["region", "dual", "region_fill", "dual_fill"],
                 "misses-vs-budget-probe-filters-charged":
                     ["dual", "dual_bypass_charged", "dual_bypass_resync_charged", "dual_bypass_split_charged",
                      "dual_bypass_resync_split_charged", "dual_bypass_bloom1024_charged",
                      "dual_bypass_bloom65536_charged"],
                 "misses-vs-budget-probe-filters":
                     ["dual", "dual_bypass", "dual_bypass_resync", "dual_bypass_split",
                      "dual_bypass_resync_split", "dual_bypass_bloom1024", "dual_bypass_bloom65536"],
                 "misses-vs-budget-non-inclusive": ["line", "dual", "line_hidden", "dual_hidden"],
                 "misses-vs-budget-variants":
                     ["dual", "dual_pool", "dual_pool_merge", "dual_pool_hash", "dual_pool_merge_hash"],
                 "misses-vs-budget-region-probe":
                     ["dual", "dual_pool", "dual_pool_merge", "dual_region_probe", "dual_pool_region_probe",
                      "dual_pool_merge_region_probe"],
                 "misses-vs-budget-fewest-lines":
                     ["dual", "dual_pool", "dual_fewest_lines", "dual_pool_fewest_lines",
                      "region_sectored_fewest_lines"],
                 "misses-vs-budget-role": ["dual", "dual_pool", "dual_role", "dual_pool_role"]}
        for family in pr.FAMILIES:
            if family[0] in names:
                self.assertEqual(pr.family_modes(family, rows), (names[family[0]], True))
        self.assertLessEqual(set(names), {family[0] for family in pr.FAMILIES})
        for family in pr.FAMILIES:  # each figure tells its modes apart by color or marker
            modes, _ = pr.family_modes(family, rows)
            looks = {(pr.MODE_STYLE[m]["color"], pr.MODE_STYLE[m]["marker"], pr.MODE_STYLE[m].get("linestyle", "-"))
                     for m in modes}
            self.assertEqual(len(looks), len(modes), family[0])
        self.assertEqual(pr.legend_label("dual_bypass_bloom1024_charged"), "dual_bypass_bloom1024_charged (equal storage)")
        self.assertIn("outside budget", pr.legend_label("dual_bypass_bloom1024"))
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder, rows=rows)
            run_main(folder)
            drawn = {p.stem for p in (folder / "plots").glob("*.png")}
            self.assertEqual(drawn, set(FIGURES) | {"misses-vs-budget-owner-bypass"} | set(names))
            with open(folder / "plots/storage-vs-misses.csv", newline="") as handle:
                self.assertEqual({p["mode"] for p in csv.DictReader(handle)}, {"line", "region", "dual"} | set(added))

    def test_unknown_mode_fails(self):
        rows = fake_rows() + [dict(fake_rows()[0], mode="dual_mystery")]
        with self.assertRaisesRegex(ValueError, "dual_mystery"):
            pr.check_modes(rows)

    def test_switch_modes_are_in_no_figure(self):
        # Decision 0025 row 12: both mode switching modes are known and drawn nowhere.
        rows = fake_rows() + [dict(fake_rows()[0], mode=m) for m in pr.SWITCH_MODES]
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder, rows=rows)
            run_main(folder)
            plain = Path(tmp) / "plain"
            plain.mkdir()
            write_summary(plain)
            run_main(plain)
            for name in FIGURES:
                self.assertEqual((folder / "plots" / f"{name}.png").read_bytes(),
                                 (plain / "plots" / f"{name}.png").read_bytes(), name)

    def test_region_sizes_need_a_choice(self):
        rows = as_text(sized_rows())
        with self.assertRaisesRegex(ValueError, "--region-lines: 4, 8"):
            pr.choose_region_lines(rows, None)
        self.assertIsNone(pr.choose_region_lines(as_text(fake_rows()), None))
        chosen = pr.at_region_lines(rows, pr.choose_region_lines(rows, 8))
        self.assertEqual({(r["mode"], r["region_lines"]) for r in chosen},
                         {("line", ""), ("software", ""), ("broadcast", ""), ("region", "8"), ("dual", "8")})
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder, rows=sized_rows())
            with self.assertRaisesRegex(SystemExit, "--region-lines"):
                run_main(folder)
            run_main(folder, "--region-lines", 4)
            for name in FIGURES:
                self.assertTrue((folder / "plots" / f"{name}.png").is_file(), name)
            with open(folder / "plots/storage-vs-misses.csv", newline="") as handle:
                points = list(csv.DictReader(handle))
            # Every size is in the storage figure: line, then region and dual at R 4 and 8.
            self.assertEqual(len(points), 3 * 5)
            self.assertEqual({(p["mode"], p["region_lines"]) for p in points},
                             {("line", ""), ("region", "4"), ("region", "8"), ("dual", "4"), ("dual", "8")})

    def test_band_is_the_interval(self):
        row = as_text(fake_rows())[1]  # line x1: median 20, interval 20 to 20.5
        self.assertEqual(pr.spread_band(row), (20, 20.5))
        self.assertEqual(pr.spread_band(dict(row, coherence_caused_misses_per_1k_ci95_low="",
                                             coherence_caused_misses_per_1k_ci95_high="")), (20, 20))

    def test_storage_ratios_floor_and_adversarial(self):
        rows = fake_rows()
        for row in rows:
            if row["workload"] == "w2":
                row["coherence_caused_misses_per_1k_median"] = 0 if row["mode"] == "line" else 0.05
        rows += [dict(row, workload="evil", pattern="adversarial") for row in fake_rows()
                 if row["workload"] == "w1"]
        for row in rows[-10:]:
            if row["mode"] != "line":
                row["coherence_caused_misses_per_1k_median"] = 1000
        rows += [dict(row, mode="dual_bypass", tracking_bits=row["tracking_bits"] - 3, bypass_table_bits=50)
                 for row in rows if row["mode"] == "dual"]
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            write_summary(folder, rows=rows)
            run_main(folder)
            with open(folder / "plots/storage-vs-misses.csv", newline="") as handle:
                points = {(p["mode"], float(p["budget_factor"])): p for p in csv.DictReader(handle)}
        # region at x0.5: w1 25 / 20; w2 0.05 and its line's 0 both floored to 0.1, so 1.
        point = points["region", 0.5]
        self.assertEqual((float(point["w1"]), float(point["w2"]), float(point["evil"])), (1.25, 1.0, 50.0))
        self.assertAlmostEqual(float(point["geometric_mean_ratio"]), (1.25 * 1.0) ** 0.5)
        self.assertEqual(point["workloads"], "2")  # evil is adversarial, so not in the mean
        # Bits used: tracking bits, plus the uncharged bypass tables.
        self.assertEqual(float(points["dual", 1]["bits_used"]), 100)
        self.assertEqual(float(points["dual_bypass", 1]["bits_used"]), 147)

    def test_no_storage_figure_without_line_at_x1(self):
        rows = [r for r in as_text(fake_rows()) if r["budget_factor"] != "1"]
        with tempfile.TemporaryDirectory() as tmp:
            self.assertFalse(pr.plot_storage(rows, ["w1", "w2"], "exclusive", Path(tmp), ("png",)))

    def test_unknown_miss_budget_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_summary(Path(tmp))
            with self.assertRaisesRegex(SystemExit, "no budget 7"):
                run_main(tmp, "--miss-budget", 7)


if __name__ == "__main__":
    unittest.main()
