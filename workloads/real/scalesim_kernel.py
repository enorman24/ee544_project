"""Accelerator phases from SCALE-Sim, a systolic-array accelerator simulator.

Runs SCALE-Sim for one GEMM, C (M x N) = A (M x K) x B (K x N), and turns its
DRAM traffic into the line accesses that replace a program's accelerator phases
(README.md, Accelerator phases from SCALE-Sim). Only DRAM-side traffic is kept:
the array reads its operands from private SRAM scratchpads, which the coherence
fabric never sees.
"""

import hashlib
import importlib.metadata
from pathlib import Path
import subprocess
import sys
import tempfile

from dgtrace import GenerationError

# The program's elements are 4-byte floats; SCALE-Sim counts one word per element.
ELEMENT_BYTES = 4
# SCALE-Sim operand, the program buffer it maps onto, and the trace operation.
STREAMS = (("ifmap", "A", "READ"), ("filter", "B", "READ"), ("ofmap", "C", "WRITE"))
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


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def element_offset(stream, index, n, k):
    """Byte offset, in the program's buffer, of SCALE-Sim element `index` of `stream`.

    SCALE-Sim stores ifmap (M x K) and ofmap (M x N) row-major, as the program
    does, but filter (K x N) column-major: its element n*K + k is B[k][n].
    """
    if stream == "filter":
        column, row = divmod(index, k)
        index = row * n + column
    return index * ELEMENT_BYTES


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


def line_accesses(traces, m, n, k, line_bytes):
    """The accelerator phase's records as (op, buffer, byte offset), and per-stream statistics.

    The three streams are merged by cycle (ifmap, filter, then ofmap within a
    cycle). Each line a row touches becomes one access, at the first element of
    the row in that line, in the order those elements appear.
    """
    counts = {"ifmap": m * k, "filter": k * n, "ofmap": m * n}
    merged, statistics = [], {}
    for rank, (stream, buffer, op) in enumerate(STREAMS):
        rows, padding = dram_rows(traces[stream], stream, counts[stream])
        elements = sorted(index for _, row in rows for index in row)
        # A GEMM needs every input element and writes every output once.
        if op == "READ" and set(elements) != set(range(counts[stream])):
            raise GenerationError(f"SCALE-Sim never reads some {stream} elements")
        if op == "WRITE" and elements != list(range(counts[stream])):
            raise GenerationError(f"SCALE-Sim does not write each {stream} element exactly once")
        merged += [(cycle, rank, row) for cycle, row in rows]
        statistics[stream] = {"buffer": buffer, "elements": len(elements), "padding_dropped": padding}
    accesses = []
    for _, rank, row in sorted(merged, key=lambda entry: entry[:2]):
        stream, buffer, op = STREAMS[rank]
        first_in_line = {}
        for index in row:
            offset = element_offset(stream, index, n, k)
            first_in_line.setdefault(offset // line_bytes, offset)
        accesses += [(op, buffer, offset) for offset in first_in_line.values()]
    for stream, buffer, _ in STREAMS:
        statistics[stream]["records"] = sum(1 for access in accesses if access[1] == buffer)
    return accesses, statistics


def report_value(report, column):
    """A column of SCALE-Sim's one-layer DETAILED_ACCESS_REPORT.csv."""
    header, values = (line.split(",") for line in report.splitlines()[:2])
    return float(values[[name.strip() for name in header].index(column)])


def run(m, n, k, line_bytes, work_parent):
    """Run SCALE-Sim for the GEMM in a temporary directory under `work_parent`.

    Returns the accesses of line_accesses() and the run details for the
    manifest. Its output files are removed; their hashes are kept.
    """
    if not 1 <= min(m, n, k) or max(m * k, k * n, m * n) > MAX_ELEMENTS:
        raise GenerationError(f"GEMM {m} x {n} x {k} needs 1 to {MAX_ELEMENTS} elements per matrix")
    topology = f"Layer, M, N, K,\ngemm, {m}, {n}, {k},\n"
    argv = [sys.executable, "-I", "-m", "scalesim.scale", "-c", "scale.cfg", "-t", "topology.csv",
            "-l", "layout.csv", "-p", "out", "-i", "gemm"]
    with tempfile.TemporaryDirectory(prefix=".scalesim-", dir=work_parent) as work:
        work = Path(work)
        (work / "scale.cfg").write_text(CONFIG)
        (work / "topology.csv").write_text(topology)
        (work / "layout.csv").write_text("Layer,\n")  # required, but unused without custom layouts
        process = subprocess.run(argv, cwd=work, stdin=subprocess.DEVNULL, capture_output=True,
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
    accesses, statistics = line_accesses(traces, m, n, k, line_bytes)
    # Its report counts the same reads; it pads the write count, so writes are
    # checked element by element in line_accesses instead.
    for stream, column in (("ifmap", "DRAM IFMAP Reads"), ("filter", "DRAM Filter Reads")):
        if statistics[stream]["elements"] != report_value(report, column):
            raise GenerationError(f"SCALE-Sim's {stream} DRAM trace disagrees with its report")
    details = {
        "tool": "SCALE-Sim",
        "version": importlib.metadata.version("scalesim"),
        "numpy": importlib.metadata.version("numpy"),
        "argv": argv,
        "config": CONFIG,
        "topology": topology,
        "gemm": {"M": m, "N": n, "K": k},
        "element_bytes": ELEMENT_BYTES,
        "dram_traces": {stream: {"sha256": sha256(traces[stream].encode()),
                                 "bytes": len(traces[stream])} for stream, _, _ in STREAMS},
        "streams": statistics,
    }
    return accesses, details
