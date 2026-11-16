#!/usr/bin/env python3
"""Tests for the real-trace converter (run by `make workload-test` and `make model-test`).

Converted traces are checked by replaying them through model_runner
(DGC_MODEL_RUNNER), never by a Python trace reader. ProgramTest traces
gemm_pipeline under Valgrind and skips when Valgrind or a C compiler is missing;
ScalesimProgramTest does the same with --scalesim and also skips without
SCALE-Sim (`make venv` installs it).
"""

import importlib.metadata
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import real_trace  # noqa: E402
import scalesim_kernel  # noqa: E402
from dgtrace import GenerationError, TraceBuilder  # noqa: E402

ROOT = HERE.parents[1]
RUNNER = ROOT / os.environ.get("DGC_MODEL_RUNNER", "build/model/model_runner")
BUILD_INFO = RUNNER.with_name(RUNNER.name + ".build.json")
# configs/default.yml and its copies that differ only in mode.
MODE_CONFIGS = {
    "line": ROOT / "configs/default.yml",
    "region": ROOT / "configs/region/region-default.yml",
    "dual": ROOT / "configs/dual/dual-default.yml",
    "software": ROOT / "configs/software/software-default.yml",
}
LINE, MEMORY = 64, 65536
CC = shutil.which("cc") or shutil.which("gcc")
VALGRIND = shutil.which("valgrind")
SCALESIM = importlib.util.find_spec("scalesim") is not None


def convert(*lines, agents=(2, 1), memory=MEMORY, kernel=None):
    """Convert Lackey log lines; marker lines are written without the **pid** prefix."""
    log = [f"**1** {text}\n" if text.startswith("DGC") else f"{text}\n" for text in lines]
    return real_trace.convert(log, LINE, memory, *agents, 0, kernel=kernel)


def records(builder):
    return [record.split() for record in builder.records]


def replay(cfg, trace):
    return subprocess.run([str(RUNNER), "--config", str(cfg), "--trace", str(trace)],
                          capture_output=True, text=True)


class TempDir(unittest.TestCase):
    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="dgc-real-test-")).resolve()
        self.addCleanup(shutil.rmtree, self.temp)


class GoldenTest(unittest.TestCase):
    def test_golden_log_converts_to_known_trace(self):
        with open(HERE / "golden-lackey.txt") as log:
            builder, details = real_trace.convert(log, LINE, MEMORY, 2, 1, 0)
        self.assertEqual(builder.render([]), (HERE / "golden.trace").read_bytes())
        self.assertEqual([(b["name"], b["base"], b["owner"]) for b in details["buffers"]],
                         [("A", 0x40, "shared"), ("B", 0xc0, "shared"), ("scratch", 0x1000, 0)])
        self.assertEqual(details["phases"], [
            {"agent": 0, "first_seq": 0, "end_seq": 8, "handed_over": ["A", "B"]},
            {"agent": 1, "first_seq": 8, "end_seq": 14, "handed_over": ["B"]},
            {"agent": 0, "first_seq": 14, "end_seq": 16, "handed_over": []}])
        self.assertEqual(details["windows"], [{"name": "steady", "first_seq": 6, "end_seq": 16}])
        self.assertEqual(details["filter_statistics"], {
            "instruction_fetches": 3, "accesses_in_buffers": 9, "accesses_outside_buffers": 3,
            "accesses_after_end": 1, "split_accesses": 2})

    def test_streaming_writes_the_same_bytes(self):
        out = io.BytesIO(TraceBuilder.header([]))
        out.seek(0, io.SEEK_END)
        with open(HERE / "golden-lackey.txt") as log:
            builder, _ = real_trace.convert(log, LINE, MEMORY, 2, 1, 0, out=out)
        self.assertEqual(out.getvalue(), (HERE / "golden.trace").read_bytes())
        self.assertEqual(builder.next_seq, 16)

    def test_golden_trace_replays_in_every_mode(self):
        for mode, cfg in MODE_CONFIGS.items():
            with self.subTest(mode=mode):
                run = replay(cfg, HERE / "golden.trace")
                self.assertEqual(run.returncode, 0, run.stderr)


TABLE = ("DGC BUF A 0x10000 128 shared", "DGC BUF B 0x10080 64 shared", "DGC BUF own 0x10100 64 0")


class ConvertTest(unittest.TestCase):
    def test_phase_markers_choose_the_agent(self):
        builder, details = convert(*TABLE, "DGC PHASE 0", " S 00010000,8", "DGC PHASE 1",
                                   " L 00010000,8", " L 00010080,4", "DGC PHASE 0", " L 00010080,4",
                                   "DGC END")
        self.assertEqual([(r[1], r[2]) for r in records(builder)],
                         [("0", "WRITE"), ("0", "HANDOFF"), ("1", "READ"), ("1", "READ"),
                          ("0", "READ")])
        self.assertEqual([p["agent"] for p in details["phases"]], [0, 1, 0])

    def test_modify_reads_then_writes_and_wide_accesses_split(self):
        builder, details = convert(*TABLE, "DGC PHASE 0", " M 00010004,4", " S 00010010,32",
                                   " L 00010021,2", "DGC END")
        self.assertEqual([(r[2], r[3], r[4]) for r in records(builder)],
                         [("READ", "0x4", "4"), ("WRITE", "0x4", "4")]
                         + [("WRITE", hex(0x10 + 8 * i), "8") for i in range(4)]
                         + [("READ", "0x21", "1"), ("READ", "0x22", "1")])
        self.assertEqual(details["filter_statistics"]["split_accesses"], 2)

    def test_placement_keeps_page_offsets(self):
        _, details = convert("DGC BUF far 0x7f0000080 16 shared", "DGC BUF A 0x10040 64 shared",
                             "DGC BUF B 0x10fc0 128 shared", "DGC BUF C 0x11080 8 shared",
                             "DGC BUF D 0x13010 8 shared", "DGC PHASE 0", "DGC END")
        # A starts the first page at its own offset. B begins in A's page and C in
        # the page where B ends, so both keep their real distance. D and far begin
        # in other pages: each takes the next page, at its own offset.
        self.assertEqual({b["name"]: b["base"] for b in details["buffers"]},
                         {"A": 0x40, "B": 0xfc0, "C": 0x1080, "D": 0x2010, "far": 0x3080})

    def test_placement_errors(self):
        for table, message in (
                (("DGC BUF A 0x10000 128 shared", "DGC BUF B 0x10040 64 shared"), "overlap"),
                (("DGC BUF A 0x10000 70000 shared",), "does not fit memory_bytes"),
                (("DGC BUF A 0x10000 64 shared", "DGC BUF A 0x20000 64 shared"), "duplicate buffer"),
                (("DGC BUF A 0x10000 0 shared",), "not a positive integer"),
                (("DGC BUF A 0x10000 64 5",), "agent 5 outside"),
                ((), "no buffers declared")):
            with self.subTest(message=message), self.assertRaisesRegex(GenerationError, message):
                convert(*table, "DGC PHASE 0", "DGC END")

    def test_handoffs_cover_whole_written_shared_buffers(self):
        builder, details = convert(
            "DGC BUF in 0x10044 100 shared", "DGC BUF out 0x10100 64 shared",
            "DGC BUF own 0x10200 64 0", "DGC PHASE 0", " S 00010044,4", " S 00010200,8",
            "DGC PHASE 0", " S 000100a0,4", "DGC PHASE 1", " L 000100a0,4", " S 00010100,4",
            "DGC PHASE 0", " L 00010100,4", "DGC END")
        handoffs = [r[1:] for r in records(builder) if r[2] == "HANDOFF"]
        # `in` covers bytes 0x44..0xa7, so lines 0x40 and 0x80. `own` is private
        # and `out` was not written, so neither is handed to agent 1; the second
        # PHASE 0 keeps the same agent, so it hands nothing over.
        self.assertEqual(handoffs, [["0", "HANDOFF", "0x40", "128", "-", "1"],
                                    ["1", "HANDOFF", "0x100", "64", "-", "0"]])
        self.assertEqual([p["handed_over"] for p in details["phases"]], [[], ["in"], ["out"], []])

    def test_handoff_goes_to_the_next_phase_only(self):
        # The CPU's handoff reaches agent 1; agent 2 never gets one, so its read
        # breaks the generators' handoff rule 1.
        with self.assertRaisesRegex(GenerationError, "without a covering HANDOFF 0->2"):
            convert(*TABLE, "DGC PHASE 0", " S 00010000,8", "DGC PHASE 1", "DGC PHASE 2",
                    " L 00010000,8", "DGC END", agents=(3, 1))

    def test_access_errors(self):
        for lines, message in (
                (("DGC PHASE 1", " L 00010100,8"), "private to agent 0"),
                (("DGC PHASE 0", " L 0001007c,8"), "straddles the end of buffer A"),
                (("DGC PHASE 0", " L 0000fffc,8"), "straddles the start of buffer A"),
                ((" L 00010000,8", "DGC PHASE 0"), "before the first PHASE")):
            with self.subTest(message=message), self.assertRaisesRegex(GenerationError, message):
                convert(*TABLE, *lines, "DGC END")

    def test_marker_errors(self):
        for lines, message in (
                (("DGC PHASE 0",), "without DGC END"),
                (("DGC PHASE 0", "DGC BUF X 0x20000 8 shared", "DGC END"), "after the first PHASE"),
                (("DGC PHASE 2", "DGC END"), "agent 2 outside"),
                (("DGC PHASE 0", "DGC STOP", "DGC END"), "malformed marker"),
                (("DGC PHASE 0", "DGC END", "DGC PHASE 1"), "after DGC END"),
                (("DGC END",), "before any PHASE"),
                (("DGC PHASE 0", "DGC WINDOW BEGIN w", "DGC END"), "inside window w"),
                (("DGC PHASE 0", "DGC WINDOW END w", "DGC END"), "not open"),
                (("DGC PHASE 0", "DGC WINDOW BEGIN w", "DGC WINDOW BEGIN v", "DGC END"),
                 "inside window w"),
                (("DGC PHASE 0", "DGC WINDOW BEGIN w", "DGC WINDOW END w", "DGC WINDOW BEGIN w",
                  "DGC END"), "duplicate window"),
                (("DGC PHASE 0", "**1** hello", "DGC END"), "unexpected client message"),
                (("DGC PHASE 0", "X 00010000,8", "DGC END"), "unrecognized Lackey line"),
                (("DGC PHASE 0", " L 0001zz00,8", "DGC END"), "invalid literal")):
            with self.subTest(message=message), self.assertRaisesRegex(GenerationError, message):
                convert(*TABLE, *lines)

    def test_errors_name_the_log_line(self):
        with self.assertRaisesRegex(GenerationError, "^log line 5: "):
            convert(*TABLE, "DGC PHASE 1", " L 00010100,8", "DGC END")


# A hand-written SCALE-Sim DRAM trace for M = N = K = 2: per row, a cycle and the
# addresses it moves (operand offset + element), with SCALE-Sim's padding (-1,
# and 1 from np.ones). With 8-byte lines each matrix row is one line.
GOLDEN_SCALESIM = {
    "ifmap": "-3.0,10000000.0,10000001.0,10000002.0\n-1.0,10000003.0,-1.0,1.0\n",
    "filter": "-3.0,20000001.0,20000002.0\n0.0,20000000.0,20000003.0,-1.0\n",
    "ofmap": "2.0,30000000.0,30000001.0\n3.0,30000002.0,30000003.0\n",
}


class ScalesimStreamTest(unittest.TestCase):
    def test_golden_snippet_becomes_known_accesses(self):
        accesses, statistics = scalesim_kernel.line_accesses(GOLDEN_SCALESIM, 2, 2, 2, 8)
        # Merged by cycle, ifmap before filter within one. Filter element 1 is
        # B[1][0] (byte 8) and element 2 is B[0][1] (byte 4), since SCALE-Sim's
        # filter is column-major; A's elements 0 and 1 share line 0, so one READ.
        self.assertEqual(accesses, [("READ", "A", 0), ("READ", "A", 8), ("READ", "B", 8),
                                    ("READ", "B", 4), ("READ", "A", 12), ("READ", "B", 0),
                                    ("READ", "B", 12), ("WRITE", "C", 0), ("WRITE", "C", 8)])
        self.assertEqual(statistics, {
            "ifmap": {"buffer": "A", "elements": 4, "padding_dropped": 2, "records": 3},
            "filter": {"buffer": "B", "elements": 4, "padding_dropped": 1, "records": 4},
            "ofmap": {"buffer": "C", "elements": 4, "padding_dropped": 0, "records": 2}})

    def test_element_offsets_for_a_non_square_gemm(self):
        # N = 3, K = 2: filter element n*K + k is B[k][n], at (k*N + n) * 4.
        self.assertEqual([scalesim_kernel.element_offset("filter", i, 3, 2) for i in range(6)],
                         [0, 12, 4, 16, 8, 20])
        self.assertEqual([scalesim_kernel.element_offset(s, 5, 3, 2) for s in ("ifmap", "ofmap")],
                         [20, 20])

    def test_stream_errors(self):
        for stream, text, message in (
                ("ifmap", "-3.0,10000000.0,10000001.0\n", "never reads some ifmap"),
                ("ofmap", GOLDEN_SCALESIM["ofmap"] + "4.0,30000003.0\n", "exactly once"),
                ("filter", "0.0,20000004.0\n", "outside the operand"),
                ("ifmap", "0.0,10000000.5\n", "outside the operand"),
                ("ofmap", "3.0,30000000.0\n2.0,30000001.0\n", "out of order")):
            with self.subTest(message=message), self.assertRaisesRegex(GenerationError, message):
                scalesim_kernel.line_accesses(GOLDEN_SCALESIM | {stream: text}, 2, 2, 2, 8)


SPLICE_TABLE = ("DGC BUF A 0x10000 64 shared", "DGC BUF B 0x10040 64 shared",
                "DGC BUF C 0x10080 64 shared", "DGC BUF own 0x10100 64 0")


class SpliceTest(unittest.TestCase):
    def test_kernel_replaces_the_accelerator_phase(self):
        builder, details = convert(
            *SPLICE_TABLE, "DGC PHASE 0", " S 00010000,4", " S 00010040,4", "DGC PHASE 1",
            " L 00010000,4", " S 00010080,4", "DGC PHASE 0", " L 00010080,4", "DGC END",
            kernel=[("READ", "A", 0), ("READ", "B", 4), ("WRITE", "C", 8)])
        # The accelerator's two Lackey accesses are dropped; SCALE-Sim's records
        # open its phase, and the HANDOFFs close each phase as before: A and B
        # to the accelerator, C (which only SCALE-Sim's stream writes) back.
        self.assertEqual([r[1:5] for r in records(builder)], [
            ["0", "WRITE", "0x0", "4"], ["0", "WRITE", "0x40", "4"],
            ["0", "HANDOFF", "0x0", "64"], ["0", "HANDOFF", "0x40", "64"],
            ["1", "READ", "0x0", "4"], ["1", "READ", "0x44", "4"], ["1", "WRITE", "0x88", "4"],
            ["1", "HANDOFF", "0x80", "64"], ["0", "READ", "0x80", "4"]])
        self.assertEqual([(p["agent"], p["first_seq"], p["end_seq"], p["handed_over"])
                          for p in details["phases"]],
                         [(0, 0, 4, ["A", "B"]), (1, 4, 8, ["C"]), (0, 8, 9, [])])
        self.assertEqual(details["filter_statistics"]["accelerator_accesses_replaced"], 2)

    def test_kernel_errors(self):
        for kernel, message in (([("READ", "D", 0)], "does not declare"),
                                ([("READ", "A", 64)], "does not fit buffer A"),
                                ([("WRITE", "own", 0)], "private to agent 0")):
            with self.subTest(message=message), self.assertRaisesRegex(GenerationError, message):
                convert(*SPLICE_TABLE, "DGC PHASE 1", "DGC END", kernel=kernel)


@unittest.skipUnless(CC and VALGRIND, "needs a C compiler (cc or gcc) and valgrind")
class ProgramTest(TempDir):
    """gemm_pipeline at N = 8, 2 iterations, traced once for every test."""

    SCALESIM = False
    # Program arguments that fail, and the error each gives.
    FAILURES = ((("0", "1"), "exited with status 2"), (("8",), "exited with status 2"),
                (("128", "1"), "does not fit memory_bytes"))

    @classmethod
    def setUpClass(cls):
        cls.out = Path(tempfile.mkdtemp(prefix="dgc-real-program-")).resolve()
        cls.process = cls.trace_program(cls.out, "8", "2")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.out)

    @classmethod
    def trace_program(cls, out, *program_args, config=MODE_CONFIGS["line"]):
        return subprocess.run(
            [sys.executable, str(HERE / "real_trace.py"), "--program", "gemm_pipeline",
             "--config", str(config), "--seed", "0", "--out-dir", str(out), "--cc", CC,
             "--valgrind", VALGRIND, *(["--scalesim"] if cls.SCALESIM else []), "--",
             *program_args],
            capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=""))

    def manifest(self):
        return json.loads((self.out / "manifest.json").read_text())

    def test_trace_and_manifest(self):
        self.assertEqual(self.process.returncode, 0, self.process.stderr)
        self.assertEqual(Path(self.process.stdout.strip()), self.out)
        manifest = self.manifest()
        self.assertIs(manifest["synthetic"], False)
        self.assertEqual(manifest["pattern"], "gemm_pipeline")
        self.assertEqual([b["name"] for b in manifest["buffers"]], ["A", "B", "C", "row_sum"])
        # Per iteration: the CPU phase hands over A and B, the kernel hands over C,
        # and the reduction phase writes only its own row_sum.
        self.assertEqual([(p["agent"], p["handed_over"]) for p in manifest["phases"]],
                         [(0, ["A", "B"]), (1, ["C"]), (0, [])] * 2)
        self.assertEqual(manifest["record_counts"]["HANDOFF"], 6)
        self.assertEqual([w["name"] for w in manifest["windows"]], ["steady"])
        self.assertEqual(manifest["windows"][0]["first_seq"], manifest["phases"][3]["first_seq"])
        self.assertEqual(manifest["windows"][0]["end_seq"], manifest["records"])
        self.assertTrue((self.out / "program.out").read_text().startswith("checksum "))

    def test_replays_in_every_mode_with_the_manifest(self):
        counts = {}
        for mode, cfg in MODE_CONFIGS.items():
            with self.subTest(mode=mode):
                process = subprocess.run(
                    [sys.executable, str(ROOT / "scripts/run_model.py"), "--binary", str(RUNNER),
                     "--build-info", str(BUILD_INFO), "--config", str(cfg), "--trace",
                     str(self.out / "trace"), "--trace-manifest", str(self.out / "manifest.json"),
                     "--output-root", str(self.temp / "runs")],
                    capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=""))
                self.assertEqual(process.returncode, 0, process.stderr)
                result = json.loads(Path(process.stdout.strip()).read_text())
                self.assertIs(result["provenance"]["trace_generator"]["synthetic"], False)
                counts[mode] = (result["counters"]["read_ops"], result["counters"]["write_ops"])
        self.assertEqual(len(set(counts.values())), 1, counts)

    def test_software_mode_needs_the_handoffs(self):
        # The negative control: without its HANDOFFs the trace still replays in a
        # hardware mode, but software mode reads stale data, and the scoreboard
        # names the read.
        kept = [line for line in (self.out / "trace").read_text().splitlines()
                if line.startswith("DGTRACE") or line[:1].isdigit() and " HANDOFF " not in line]
        stripped = [kept[0]] + [f"{seq} {line.split(' ', 1)[1]}" for seq, line in enumerate(kept[1:])]
        trace = self.temp / "no-handoff.trace"
        trace.write_text("\n".join(stripped) + "\n")
        self.assertEqual(replay(MODE_CONFIGS["line"], trace).returncode, 0)
        run = replay(MODE_CONFIGS["software"], trace)
        self.assertNotEqual(run.returncode, 0)
        self.assertRegex(run.stderr, r"scoreboard: seq \d+ read data")
        seq = int(run.stderr.split("scoreboard: seq ")[1].split()[0])
        _, agent, op, addr, *_ = stripped[1 + seq].split()
        line = int(addr, 16) // LINE
        writers = {fields[1] for fields in (r.split() for r in stripped[1:1 + seq])
                   if fields[2] == "WRITE" and int(fields[3], 16) // LINE == line}
        # A stale read is a READ of a line that only another agent wrote.
        self.assertEqual(op, "READ")
        self.assertEqual(writers - {agent}, writers)
        self.assertTrue(writers)

    def test_failures_leave_the_directory_unchanged(self):
        out = self.temp / "out"
        out.mkdir()
        for args, message in self.FAILURES:
            with self.subTest(args=args):
                process = self.trace_program(out, *args)
                self.assertEqual(process.returncode, 1)
                self.assertIn(message, process.stderr)
                self.assertEqual(list(out.iterdir()), [])


@unittest.skipUnless(SCALESIM, "needs SCALE-Sim (make venv)")
class ScalesimProgramTest(ProgramTest):
    """The same with --scalesim: the replay, negative-control and failure tests are
    inherited; the accelerator phases are SCALE-Sim's records."""

    SCALESIM = True
    FAILURES = ((("0", "1"), "needs 1 to"), (("x", "1"), "first argument"),
                (("8",), "exited with status 2"))

    def test_trace_and_manifest(self):
        self.assertEqual(self.process.returncode, 0, self.process.stderr)
        manifest = self.manifest()
        self.assertIs(manifest["synthetic"], False)
        self.assertEqual(manifest["pattern"], "gemm_pipeline_scalesim")
        self.assertEqual(manifest["tracer"]["tool"], "valgrind --tool=lackey --trace-mem=yes")
        model = manifest["accelerator_model"]
        self.assertEqual((model["tool"], model["version"], model["gemm"]),
                         ("SCALE-Sim", importlib.metadata.version("scalesim"),
                          {"M": 8, "N": 8, "K": 8}))
        self.assertEqual([(p["agent"], p["handed_over"]) for p in manifest["phases"]],
                         [(0, ["A", "B"]), (1, ["C"]), (0, [])] * 2)
        # Each accelerator phase is SCALE-Sim's records, then its one HANDOFF (C).
        kernel_records = sum(s["records"] for s in model["streams"].values())
        for phase in manifest["phases"][1::3]:
            self.assertEqual(phase["end_seq"] - phase["first_seq"], kernel_records + 1)
        self.assertGreater(manifest["filter_statistics"]["accelerator_accesses_replaced"], 0)
        self.assertIn("SCALE-Sim", (self.out / "trace").read_text().splitlines()[0])


if __name__ == "__main__":
    unittest.main(verbosity=2)
