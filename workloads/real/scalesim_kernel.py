"""Accelerator phases from SCALE-Sim, a systolic-array accelerator simulator.

Runs SCALE-Sim once per GEMM shape, C (M x N) = A (M x K) x B (K x N), and turns
its DRAM traffic into the line accesses that replace a program's accelerator
phases (README.md, Accelerator phases from SCALE-Sim). Only DRAM-side traffic is
kept: the array reads its operands from private SRAM scratchpads, which the
coherence fabric never sees.
"""

import hashlib
import importlib.metadata
from pathlib import Path
import subprocess
import sys
import tempfile
from typing import NamedTuple

from dgtrace import GenerationError

# The programs' elements are 4-byte floats; SCALE-Sim counts one word per element.
ELEMENT_BYTES = 4
# SCALE-Sim operand, the GEMM operand it holds, and the trace operation.
STREAMS = (("ifmap", "a", "READ"), ("filter", "b", "READ"), ("ofmap", "c", "WRITE"))
# Each operand's base in SCALE-Sim's address space. None is near 0 or 1, so the
# two padding values in its DRAM traces (-1 for an empty slot, and 1 where it
# widens a row with np.ones) never look like an element.
OFFSETS = {"ifmap": 10_000_000, "filter": 20_000_000, "ofmap": 30_000_000}
MAX_ELEMENTS = 10_000_000
# An 8x8 output-stationary array with 1 KB (1024 words) of SRAM per operand,
# half of it active while the other half prefetches. InterfaceBandwidth CALC
# (SCALE-Sim's estimate mode) is the one that fetches every element in 3.0.0;
# USER mode skipped some. The layout and request-buffer values are SCALE-Sim's
# sample values, unused without custom layouts.
CONFIG = f"""[general]
run_name = gemm

[architecture_presets]
ArrayHeight = 8
ArrayWidth = 8
IfmapSramSzkB = 1
FilterSramSzkB = 1
OfmapSramSzkB = 1
IfmapOffset = {OFFSETS["ifmap"]}
FilterOffset = {OFFSETS["filter"]}
OfmapOffset = {OFFSETS["ofmap"]}
Dataflow = os
ReadRequestBuffer = 32
WriteRequestBuffer = 32

[layout]
IfmapCustomLayout = False
IfmapSRAMBankBandwidth = 10
IfmapSRAMBankNum = 10
IfmapSRAMBankPort = 2
FilterCustomLayout = False
FilterSRAMBankBandwidth = 10
FilterSRAMBankNum = 10
FilterSRAMBankPort = 2

[sparsity]
SparsitySupport = false

[run_presets]
InterfaceBandwidth = CALC
UseRamulatorTrace = False
"""
ARGV = [sys.executable, "-I", "-m", "scalesim.scale", "-c", "scale.cfg", "-t", "topology.csv",
        "-l", "layout.csv", "-p", "out", "-i", "gemm"]


class Operand(NamedTuple):
    """Where a GEMM operand lies in a program buffer: its element [r][c] is
    element offset + r * row_stride + c * col_stride of the buffer."""
    buffer: str
    offset: int
    row_stride: int
    col_stride: int


class Gemm(NamedTuple):
    """C (m x n) = A (m x k) x B (k x n)."""
    m: int
    n: int
    k: int
    a: Operand
    b: Operand
    c: Operand


def row_major(buffer, columns):
    """An operand that is a whole row-major matrix at the start of `buffer`."""
    return Operand(buffer, 0, columns, 1)


def operands(gemm):
    """(operand, rows, columns, trace operation) for A, B and C."""
    return ((gemm.a, gemm.m, gemm.k, "READ"), (gemm.b, gemm.k, gemm.n, "READ"),
            (gemm.c, gemm.m, gemm.n, "WRITE"))


def byte_offsets(operand, rows, columns):
    """The byte offset, in its buffer, of each element of an operand."""
    return ((operand.offset + row * operand.row_stride + column * operand.col_stride)
            * ELEMENT_BYTES for row in range(rows) for column in range(columns))


def check_shape(m, n, k):
    if not 1 <= min(m, n, k) or max(m * k, k * n, m * n) > MAX_ELEMENTS:
        raise GenerationError(f"GEMM {m} x {n} x {k} needs 1 to {MAX_ELEMENTS} elements per matrix")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def element_offset(stream, index, gemm):
    """Byte offset, in its operand's buffer, of SCALE-Sim element `index` of `stream`.

    SCALE-Sim numbers ifmap (M x K) and ofmap (M x N) row-major, but filter
    (K x N) column-major: its element n*K + k is B[k][n].
    """
    if stream == "ifmap":
        (row, column), operand = divmod(index, gemm.k), gemm.a
    elif stream == "filter":
        (column, row), operand = divmod(index, gemm.k), gemm.b
    else:
        (row, column), operand = divmod(index, gemm.n), gemm.c
    return (operand.offset + row * operand.row_stride + column * operand.col_stride) * ELEMENT_BYTES


def dram_rows(text, stream, count):
    """One stream's DRAM trace as (cycle, element indices) rows in SCALE-Sim's
    order, and the number of padding entries dropped. Each row is what one
    cycle moves: `cycle, address, address, ...`, addresses written as floats."""
    rows, padding, previous = [], 0, None
    for number, line in enumerate(text.splitlines(), 1):
        fields = line.rstrip(",").split(",")
        cycle = float(fields[0])
        if previous is not None and cycle <= previous:
            raise GenerationError(f"SCALE-Sim {stream} DRAM trace line {number}: cycles out of order")
        previous = cycle
        indices = []
        for field in fields[1:]:
            address = float(field)
            index = int(address) - OFFSETS[stream]
            if address in (-1.0, 1.0):
                padding += 1
            elif address != int(address) or not 0 <= index < count:
                raise GenerationError(f"SCALE-Sim {stream} DRAM trace line {number}: address "
                                      f"{field} is outside the operand")
            else:
                indices.append(index)
        rows.append((cycle, indices))
    return rows, padding


def parse(traces, m, n, k):
    """The three DRAM traces as one list of (stream rank, element indices) rows,
    merged by cycle (ifmap, filter, then ofmap within a cycle), and per-stream
    statistics. Fails unless every A and B element is read and every C element
    written exactly once."""
    counts = {"ifmap": m * k, "filter": k * n, "ofmap": m * n}
    merged, statistics = [], {}
    for rank, (stream, _, op) in enumerate(STREAMS):
        rows, padding = dram_rows(traces[stream], stream, counts[stream])
        elements = sorted(index for _, row in rows for index in row)
        if op == "READ" and set(elements) != set(range(counts[stream])):
            raise GenerationError(f"SCALE-Sim never reads some {stream} elements")
        if op == "WRITE" and elements != list(range(counts[stream])):
            raise GenerationError(f"SCALE-Sim does not write each {stream} element exactly once")
        merged += [(cycle, rank, row) for cycle, row in rows]
        statistics[stream] = {"elements": len(elements), "padding_dropped": padding}
    return [(rank, row) for _, rank, row in sorted(merged, key=lambda entry: entry[:2])], statistics


def line_accesses(rows, gemm, line_bytes, base_of):
    """The GEMM's records as (op, buffer, byte offset in the buffer).

    Each line a row touches becomes one access, at the row's first element in
    that line, in the order those elements appear. `base_of` gives each
    buffer's model address, since lines are model-address lines.
    """
    accesses = []
    for rank, row in rows:
        stream, name, op = STREAMS[rank]
        buffer = getattr(gemm, name).buffer
        first_in_line = {}
        for index in row:
            offset = element_offset(stream, index, gemm)
            first_in_line.setdefault((base_of[buffer] + offset) // line_bytes, offset)
        accesses += [(op, buffer, offset) for offset in first_in_line.values()]
    return accesses


def report_value(report, column):
    """A column of SCALE-Sim's one-layer DETAILED_ACCESS_REPORT.csv."""
    header, values = (line.split(",") for line in report.splitlines()[:2])
    return float(values[[name.strip() for name in header].index(column)])


def run(m, n, k, work_parent):
    """Run SCALE-Sim for one GEMM shape in a temporary directory under `work_parent`.

    Returns the rows of parse() and the run details for the manifest. Its
    output files are removed; their hashes are kept.
    """
    check_shape(m, n, k)
    topology = f"Layer, M, N, K,\ngemm, {m}, {n}, {k},\n"
    with tempfile.TemporaryDirectory(prefix=".scalesim-", dir=work_parent) as work:
        work = Path(work)
        (work / "scale.cfg").write_text(CONFIG)
        (work / "topology.csv").write_text(topology)
        (work / "layout.csv").write_text("Layer,\n")  # required, but unused without custom layouts
        process = subprocess.run(ARGV, cwd=work, stdin=subprocess.DEVNULL, capture_output=True,
                                 text=True)
        results = work / "out" / "gemm"
        # SCALE-Sim exits with status 0 when it rejects an input, so look for its output too.
        try:
            traces = {stream: (results / "layer0" / f"{stream.upper()}_DRAM_TRACE.csv").read_text()
                      for stream, _, _ in STREAMS}
            report = (results / "DETAILED_ACCESS_REPORT.csv").read_text()
        except OSError:
            traces = None
        if process.returncode != 0 or traces is None:
            tail = (process.stdout + process.stderr).strip().splitlines()[-3:]
            raise GenerationError(f"SCALE-Sim failed (status {process.returncode}): "
                                  + " | ".join(tail))
    rows, statistics = parse(traces, m, n, k)
    # Its report counts the same reads; it pads the write count, so writes are
    # checked element by element in parse() instead.
    for stream, column in (("ifmap", "DRAM IFMAP Reads"), ("filter", "DRAM Filter Reads")):
        if statistics[stream]["elements"] != report_value(report, column):
            raise GenerationError(f"SCALE-Sim's {stream} DRAM trace disagrees with its report")
    details = {
        "gemm": {"M": m, "N": n, "K": k},
        "topology": topology,
        "dram_traces": {stream: {"sha256": sha256(traces[stream].encode()),
                                 "bytes": len(traces[stream])} for stream, _, _ in STREAMS},
        "streams": statistics,
        "instances": 0,
        "records": 0,
    }
    return rows, details


class Accelerator:
    """The records of each GEMM an accelerator phase runs, from SCALE-Sim.

    SCALE-Sim runs once per GEMM shape, in a temporary directory under
    `work_parent`; a GEMM that repeats (the same weights every token) reuses
    its records.
    """

    def __init__(self, line_bytes, work_parent):
        self.line_bytes = line_bytes
        self.work_parent = work_parent
        self.runs = {}        # (m, n, k) -> (rows, details), in first-run order
        self.records_of = {}  # Gemm -> its records

    def records(self, gemm, base_of):
        shape = (gemm.m, gemm.n, gemm.k)
        if shape not in self.runs:
            self.runs[shape] = run(*shape, self.work_parent)
        rows, details = self.runs[shape]
        if gemm not in self.records_of:
            self.records_of[gemm] = line_accesses(rows, gemm, self.line_bytes, base_of)
        records = self.records_of[gemm]
        details["instances"] += 1
        details["records"] += len(records)
        return records

    def details(self):
        return {
            "tool": "SCALE-Sim",
            "version": importlib.metadata.version("scalesim"),
            "numpy": importlib.metadata.version("numpy"),
            "argv": ARGV,
            "config": CONFIG,
            "element_bytes": ELEMENT_BYTES,
            "gemms": [details for _, details in self.runs.values()],
        }
