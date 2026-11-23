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
           "bypass-eligible-share", "tracking-bits"]
COLUMNS = (["workload", "mode", "read_grant", "budget", "budget_factor", "tracking_bits",
            "smallest_sufficient_budget"]
           + [f"{m}_{s}" for m in ("coherence_caused_misses_per_1k", "bypass_eligible_share")
              for s in ("median", "min", "max")]
           + ["data_miss_causes.cold_per_1k_median", "data_miss_causes.coherence_per_1k_median",
              "permission_miss_causes.shared_grant_per_1k_median"])


def fake_rows():
    rows = []
    for workload in ("w1", "w2"):
        for mode in ("line", "region", "dual"):
            for budget, factor in (("x2", 2), ("x1", 1), ("x0.5", 0.5)):
                misses = 10 * (3 - factor if factor < 2 else 0)
                rows.append(dict(workload=workload, mode=mode, read_grant="exclusive", budget=budget,
                                 budget_factor=factor, tracking_bits=100 * factor,
                                 smallest_sufficient_budget="x2" if mode == "line" else "",
                                 coherence_caused_misses_per_1k_median=misses,
                                 coherence_caused_misses_per_1k_min=misses,
                                 coherence_caused_misses_per_1k_max=misses + 1,
                                 bypass_eligible_share_median=0.5, bypass_eligible_share_min=0.4,
                                 bypass_eligible_share_max=0.6,
                                 **{"data_miss_causes.cold_per_1k_median": 3,
                                    "data_miss_causes.coherence_per_1k_median": misses,
                                    "permission_miss_causes.shared_grant_per_1k_median": 1}))
        rows.append(dict(workload=workload, mode="software", read_grant="", budget="", budget_factor="",
                         tracking_bits=0, smallest_sufficient_budget="",
                         coherence_caused_misses_per_1k_median=5))
    return rows


def write_summary(folder, drop=()):
    columns = [c for c in COLUMNS if c not in drop]
    with open(folder / "summary.csv", "w", newline="") as handle:
        writer = csv.DictWriter(handle, columns, restval="", extrasaction="ignore")
        writer.writeheader()
        writer.writerows(fake_rows())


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

    def test_unknown_mode_fails(self):
        rows = fake_rows() + [dict(fake_rows()[0], mode="dual_mystery")]
        with self.assertRaisesRegex(ValueError, "dual_mystery"):
            pr.check_modes(rows)

    def test_unknown_miss_budget_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_summary(Path(tmp))
            with self.assertRaisesRegex(SystemExit, "no budget 7"):
                run_main(tmp, "--miss-budget", 7)


if __name__ == "__main__":
    unittest.main()
