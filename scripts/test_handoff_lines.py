#!/usr/bin/env python3
"""Tests for handoff_lines.py on a hand-written trace and one generated trace."""

import contextlib
import csv
import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import handoff_lines as hl  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
PRESET = "handoff-small"
CONFIG = "configs/workloads/workloads-small-plru.yml"

# Two HANDOFFs, of two lines and one line; the POLICY declaration and comments are not records.
TRACE = """DGTRACE 1
POLICY 0x1000 128 software
# a comment with seven words in it here
0 0 WRITE 0x1000 8 0x1 -
1 0 HANDOFF 0x1000 128 - 1
2 1 READ 0x1000 8 0x1 -
3 1 HANDOFF 0x1040 64 - 0
"""


def read_rows(path):
    with open(path, newline="", encoding="utf-8") as handle:
        return list(csv.DictReader(handle))


class CountTest(unittest.TestCase):
    def test_counts_records_and_lines(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp) / "trace"
            trace.write_text(TRACE, encoding="utf-8")
            sha = hashlib.sha256(TRACE.encode()).hexdigest()
            self.assertEqual(hl.count_handoffs(trace, 64), (sha, 2, 3))
            (Path(tmp) / "manifest.json").write_text(json.dumps({"geometry": {"line_bytes": 64}}))
            out = Path(tmp) / "lines.csv"
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(hl.main(["--out", str(out), "--trace", str(trace)]), 0)
            self.assertEqual(read_rows(out), [{"trace_sha256": sha, "handoff_records": "2",
                                               "handoff_lines_covered": "3"}])

    def test_rejects_partial_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            trace = Path(tmp) / "trace"
            trace.write_text(TRACE, encoding="utf-8")
            with self.assertRaises(ValueError):
                hl.count_handoffs(trace, 256)


class RawCsvTest(unittest.TestCase):
    """A raw.csv's software row names a generated trace, which is made again and checked."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        out = subprocess.run(
            [sys.executable, str(ROOT / "workloads/generators/generate.py"), "--preset",
             str(ROOT / "workloads/generators/presets" / f"{PRESET}.yml"), "--config", str(ROOT / CONFIG),
             "--seed", "1", "--out-root", cls.tmp.name], capture_output=True, text=True, check=True)
        trace = Path(out.stdout.strip()) / "trace"
        cls.expected = hl.count_handoffs(trace, 64)
        manifest = json.loads((trace.parent / "manifest.json").read_text(encoding="utf-8"))
        cls.preset_sha = manifest["preset"]["sha256"]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_raw(self, trace_sha, handoff_ops, options=()):
        results = Path(self.tmp.name) / f"results-{trace_sha[:8]}-{handoff_ops}-{len(options)}"
        results.mkdir()
        (results / "experiment.yml").write_text(f"base_config: {CONFIG}\n", encoding="utf-8")
        fields = ["workload", "synthetic", "preset_sha256", "seed", "mode", "trace_sha256", "handoff_ops"]
        with open(results / "raw.csv", "w", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, fields)
            writer.writeheader()
            for mode in ("line", "software", "software_uncached", "software_mixed"):
                writer.writerow({"workload": PRESET, "synthetic": "True", "preset_sha256": self.preset_sha,
                                 "seed": "1", "mode": mode, "trace_sha256": trace_sha, "handoff_ops": handoff_ops})
        out = results / "lines.csv"
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            code = hl.main(["--out", str(out), "--work-root", str(results / "work"), *options,
                            str(results / "raw.csv")])
        return code, out, results / "work"

    def test_made_again_matches(self):
        sha, records, lines = self.expected
        self.assertGreater(lines, records)
        code, out, work = self.run_raw(sha, records)
        self.assertEqual(code, 0)
        self.assertEqual(read_rows(out), [{"trace_sha256": sha, "handoff_records": str(records),
                                           "handoff_lines_covered": str(lines)}])
        self.assertEqual(list(work.iterdir()), [])

    def test_presets_directory_is_used(self):
        empty = Path(self.tmp.name) / "no-presets"
        empty.mkdir()
        code, out, _ = self.run_raw(self.expected[0], self.expected[1], ["--presets", str(empty)])
        self.assertEqual(code, 1)
        self.assertFalse(out.exists())

    def test_sha_mismatch_writes_nothing(self):
        code, out, _ = self.run_raw("0" * 64, self.expected[1])
        self.assertEqual(code, 1)
        self.assertFalse(out.exists())

    def test_handoff_count_mismatch_writes_nothing(self):
        code, out, _ = self.run_raw(self.expected[0], self.expected[1] + 1)
        self.assertEqual(code, 1)
        self.assertFalse(out.exists())


if __name__ == "__main__":
    unittest.main()
