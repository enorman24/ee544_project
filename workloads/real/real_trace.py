#!/usr/bin/env python3
"""Trace a real program under Valgrind Lackey and convert it to trace v1.

usage: real_trace.py --program NAME --config RUN.yml --seed N --out-dir DIR
                     [--scalesim] [--inputs DIR] [--cc CC] [--valgrind VALGRIND]
                     -- PROGRAM_ARGS...

Compiles workloads/real/NAME.c, runs it under `valgrind --tool=lackey
--trace-mem=yes` with the log on a pipe (it is never stored), converts the log
as it streams, and writes `trace`, `manifest.json` (`synthetic: false`), the
binary `program` and its output `program.out` into DIR. With --scalesim, each
accelerator phase is SCALE-Sim's DRAM traffic for the program's GEMMs instead
of the CPU running the kernel (scalesim_kernel.py). A program built on
downloaded files (llama_decode) takes them from --inputs, checked against
pinned hashes. README.md gives the marker, placement, HANDOFF, SCALE-Sim and
input rules. The converted trace goes through
dgtrace.TraceBuilder, which writes it as it is built and enforces the
generators' handoff rules; the C++ parser stays the only trace reader. Exit 0
on success (prints DIR), 1 on failure, with no file in DIR written.
"""

import argparse
import bisect
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
GENERATORS = ROOT / "workloads" / "generators"
# Explicit, since `python -I` (used for programs with downloaded inputs) leaves
# the script's own directory off the path.
sys.path[:0] = [str(HERE), str(GENERATORS)]

import generate  # noqa: E402
from dgtrace import GenerationError, TraceBuilder, rng_stream  # noqa: E402
import scalesim_kernel  # noqa: E402

VERSION = 1
# Placement keeps each address's offset in its page (README.md, Buffer placement).
PAGE_BYTES = 4096
# The trace format's seq limit; TraceBuilder writes records as it builds them.
MAX_RECORDS = 1 << 32
CFLAGS = ("-O2", "-g")


def gemm_pipeline_gemm(args):
    """gemm_pipeline N: C = A x B, all N x N row-major."""
    n = int(args[0])
    return scalesim_kernel.Gemm(n, n, n, *(scalesim_kernel.row_major(name, n) for name in "ABC"))


# Per program: its descriptions without and with --scalesim; for a program that
# prints no GEMM markers, the GEMM every accelerator phase runs, from its
# arguments; the downloaded files it is built from (README.md, Pinned inputs),
# by SHA-256; the libraries it links; the headers it includes from this directory
# (hashed into the manifest's source identity); and `"handoffs": "acquire_buffer"`
# for a program with three or more agents (README.md, HANDOFFs).
PROGRAMS = {
    "gemm_pipeline": {
        "description": "CPU writes A and B, the kernel (run on the CPU, labeled accelerator) "
                       "computes C = A x B, the CPU reduces C; repeated per batch",
        "scalesim_description": "CPU writes A and B, SCALE-Sim's systolic array computes C = A x B "
                                "(its DRAM traffic stands in for the kernel), the CPU reduces C; "
                                "repeated per batch",
        "gemm": gemm_pipeline_gemm,
    },
    "llama_decode": {
        "description": "LLM token decode with llama2.c and stories260K: the CPU runs the embedding "
                       "lookup, RMSnorm, RoPE, softmax, SwiGLU and sampling; the matrix "
                       "multiplies and attention run on the CPU too, labeled accelerator; "
                       "per token",
        "scalesim_description": "LLM token decode with llama2.c and stories260K: the CPU runs the "
                                "embedding lookup, RMSnorm, RoPE, softmax, SwiGLU and sampling; "
                                "SCALE-Sim's DRAM traffic for each matrix multiply and attention "
                                "GEMM stands in for the accelerator; per token",
        "inputs": {
            "run.c": "9c4f2d5c6ae01b71726d1cc37530d71e60bff0ec7cc012565f16a43c1ca658bd",
            "stories260K.bin": "b0a507e7ad0f626624f17112325e66691f9076d622e1d3274d103d00299f2696",
            "tok512.bin": "037cb335abb25d1fa9e8ecae30ed2a3a8ace9302862ebcdc05d51a6bbb10c312",
        },
        "libs": ("-lm",),
    },
    "hash_index": {
        "description": "A hash index shared by four CPU threads and a lookup accelerator under a "
                       "YCSB-style GET/PUT mix with Zipf-distributed keys; the accelerator's GETs "
                       "run on the CPU too, labeled accelerator; threads take turns holding the "
                       "baton",
        "libs": ("-pthread", "-lm"),
        "headers": ("baton.h",),
        "handoffs": "acquire_buffer",
    },
    "stencil_tiles": {
        "description": "A 2D block Jacobi stencil: four CPU tiles side by side in the upper half "
                       "of the grid, the accelerator's tile the lower half (run on the CPU, "
                       "labeled accelerator); threads take turns holding the baton",
        "libs": ("-pthread",),
        "headers": ("baton.h",),
        "handoffs": "acquire_buffer",
    },
}


class Buffer:
    def __init__(self, name, start, size, owner):
        self.name, self.start, self.size, self.owner = name, start, size, owner
        self.end = start + size
        self.base = None  # model address, set by place()


def pieces(addr, size):
    """Naturally aligned pieces of 1, 2, 4 or 8 bytes covering [addr, addr + size).
    Each lies within one line, since lines are at least 8 bytes."""
    while size:
        piece = 8
        while piece > size or addr % piece:
            piece //= 2
        yield addr, piece
        addr += piece
        size -= piece


class Converter:
    """Turns Lackey log lines into TraceBuilder records, one line at a time.

    With `accelerator` (a scalesim_kernel.Accelerator), each accelerator phase
    is SCALE-Sim's records for its GEMMs instead of the accesses Lackey logs in
    it. The GEMMs are the phase's GEMM markers, or `phase_gemm` at the start of
    every accelerator phase for a program that prints none.

    With `acquire_buffers`, a PHASE change hands nothing over. Instead, at an
    agent's first access to a shared buffer in each phase, every other agent
    that wrote lines of it this agent has not seen hands over the whole buffer
    (README.md, HANDOFFs), so any number of agents may read what others wrote.
    """

    def __init__(self, builder, accelerator=None, phase_gemm=None, acquire_buffers=False):
        self.b = builder
        self.accelerator = accelerator
        self.phase_gemm = phase_gemm
        self.acquire_buffers = acquire_buffers
        self.acquired = set()    # shared buffers the running phase has acquired
        self.buffers = []        # in table order
        self.named = {}          # name -> buffer
        self.base_of = {}        # name -> model address, set by place()
        self.by_start = []       # sorted by real address
        self.starts = []
        self.agent = None        # running agent; None before the first PHASE
        self.written = set()     # names of shared buffers written since the last handoff
        self.phases = []
        self.windows = []
        self.open_window = None
        self.ended = False
        # The running accelerator phase's latest GEMM, and the lines Lackey has
        # seen the kernel read and write since it began, for check_kernel().
        self.kernel_gemm = None
        self.kernel_read, self.kernel_written = set(), set()
        self.lines_of_gemm = {}  # Gemm -> (all lines, written lines)
        self.stats = {"instruction_fetches": 0, "accesses_in_buffers": 0,
                      "accesses_outside_buffers": 0, "accesses_after_end": 0,
                      "split_accesses": 0}
        if accelerator is not None:
            self.stats["accelerator_accesses_replaced"] = 0

    def line(self, text):
        if text.startswith("I  "):
            self.stats["instruction_fetches"] += 1
        elif text[:3] in (" L ", " S ", " M "):
            addr, size = text[3:].split(",")
            self.access(text[1], int(addr, 16), int(size))
        elif text.startswith("**"):
            words = text.split()
            if len(words) < 2 or words[1] != "DGC":
                raise GenerationError(f"unexpected client message: {text.rstrip()}")
            self.marker(words[2:])
        elif not text.startswith("=="):  # Valgrind's own messages
            raise GenerationError(f"unrecognized Lackey line: {text.rstrip()}")

    def marker(self, words):
        if self.ended:
            raise GenerationError(f"marker {' '.join(words)} after DGC END")
        command, args = (words[0], words[1:]) if words else ("", [])
        if command == "BUF" and len(args) == 4:
            self.declare(*args)
        elif command == "PHASE" and len(args) == 1:
            self.phase(self.agent_number(args[0]))
        elif command == "GEMM" and len(args) == 15:
            self.gemm_marker(args)
        elif command == "WINDOW" and len(args) == 2 and args[0] in ("BEGIN", "END"):
            self.window(*args)
        elif command == "END" and not args:
            self.end()
        else:
            raise GenerationError(f"malformed marker DGC {' '.join(words)}")

    def agent_number(self, text):
        if not text.isdigit() or int(text) >= self.b.agent_count:
            raise GenerationError(f"agent {text} outside 0..{self.b.agent_count - 1}")
        return int(text)

    def declare(self, name, address, size, owner):
        if self.agent is not None:
            raise GenerationError(f"buffer {name} declared after the first PHASE")
        if name in self.named:
            raise GenerationError(f"duplicate buffer {name}")
        if not size.isdigit() or int(size) == 0:
            raise GenerationError(f"buffer {name} size {size} is not a positive integer")
        owner = None if owner == "shared" else self.agent_number(owner)
        self.named[name] = Buffer(name, int(address, 16), int(size), owner)
        self.buffers.append(self.named[name])
        self.by_start = sorted(self.buffers, key=lambda buf: buf.start)
        self.starts = [buf.start for buf in self.by_start]

    def place(self):
        """Give each buffer its model address (README.md, Buffer placement)."""
        if not self.buffers:
            raise GenerationError("no buffers declared before the first PHASE")
        previous = None
        for buf in self.by_start:
            if previous is None:
                buf.base = buf.start % PAGE_BYTES
            elif buf.start < previous.end:
                raise GenerationError(f"buffers {previous.name} and {buf.name} overlap")
            elif buf.start // PAGE_BYTES == (previous.end - 1) // PAGE_BYTES:
                buf.base = previous.base + buf.start - previous.start
            else:
                next_page = -(-(previous.base + previous.size) // PAGE_BYTES) * PAGE_BYTES
                buf.base = next_page + buf.start % PAGE_BYTES
            if buf.base + buf.size > self.b.memory_bytes:
                raise GenerationError(f"buffer {buf.name} ({buf.size} B at model address "
                                      f"0x{buf.base:x}) does not fit memory_bytes "
                                      f"{self.b.memory_bytes}; use a larger configuration")
            self.base_of[buf.name] = buf.base
            previous = buf

    def access(self, kind, addr, size):
        if self.ended:
            # Teardown, such as free() reusing a buffer for its own lists.
            self.stats["accesses_after_end"] += 1
            return
        # In an accelerator phase with SCALE-Sim, this is the kernel the CPU runs;
        # SCALE-Sim's records stand in for it, and check_kernel() uses its lines.
        replaced = self.accelerator is not None and self.agent in self.b.accels
        if replaced:
            self.stats["accelerator_accesses_replaced"] += 1
        i = bisect.bisect_right(self.starts, addr) - 1
        buf = self.by_start[i] if i >= 0 and addr < self.by_start[i].end else None
        if buf is None:
            following = self.by_start[i + 1] if i + 1 < len(self.by_start) else None
            if following is not None and addr + size > following.start:
                raise GenerationError(f"access 0x{addr:x} size {size} straddles the start "
                                      f"of buffer {following.name}")
            if not replaced:
                self.stats["accesses_outside_buffers"] += 1
            return
        if addr + size > buf.end:
            raise GenerationError(f"access 0x{addr:x} size {size} straddles the end of "
                                  f"buffer {buf.name}")
        if self.agent is None:
            raise GenerationError(f"access to buffer {buf.name} before the first PHASE")
        if buf.owner is not None and buf.owner != self.agent:
            raise GenerationError(f"agent {self.agent} accesses buffer {buf.name}, "
                                  f"private to agent {buf.owner}")
        if self.agent in self.b.accels:
            model = buf.base + addr - buf.start
            lines = range(model - model % self.b.line_bytes, model + size, self.b.line_bytes)
            if kind in "LM":
                self.kernel_read.update(lines)
            if kind in "SM":
                self.kernel_written.update(lines)
        if replaced:
            return
        if self.acquire_buffers and buf.owner is None and buf.name not in self.acquired:
            self.acquired.add(buf.name)
            start = buf.base - buf.base % self.b.line_bytes
            self.b.acquire_range(self.agent, start,
                                 self.b.round_to_lines(buf.base + buf.size - start))
        self.stats["accesses_in_buffers"] += 1
        parts = list(pieces(buf.base + addr - buf.start, size))
        if len(parts) > 1:
            self.stats["split_accesses"] += 1
        for piece_addr, piece_size in parts:
            if kind in "LM":
                self.b.read(self.agent, piece_addr, piece_size)
            if kind in "SM":
                self.b.write(self.agent, piece_addr, piece_size)
        if kind in "SM" and buf.owner is None:
            self.written.add(buf.name)

    def gemm_marker(self, args):
        """DGC GEMM M N K, then buffer, offset, row stride and column stride for each
        of A, B and C (README.md, GEMM markers)."""
        if self.agent not in self.b.accels:
            raise GenerationError("GEMM outside an accelerator phase")
        m, n, k = (int(arg) for arg in args[:3])
        a, b, c = (scalesim_kernel.Operand(name, int(offset), int(row_stride), int(col_stride))
                   for name, offset, row_stride, col_stride in (args[3:7], args[7:11], args[11:]))
        self.gemm(scalesim_kernel.Gemm(m, n, k, a, b, c))

    def gemm(self, gemm):
        """A GEMM of the running accelerator phase: check the previous one, check
        that each operand lies inside its buffer and, with SCALE-Sim, add its
        records."""
        self.check_kernel()
        scalesim_kernel.check_shape(gemm.m, gemm.n, gemm.k)
        for operand, rows, columns, _ in scalesim_kernel.operands(gemm):
            buf = self.named.get(operand.buffer)
            if buf is None:
                raise GenerationError(f"a GEMM operand names buffer {operand.buffer}, which the "
                                      "program does not declare")
            if buf.owner is not None and buf.owner != self.agent:
                raise GenerationError(f"agent {self.agent} accesses buffer {buf.name}, "
                                      f"private to agent {buf.owner}")
            if operand.offset < 0 or min(operand.row_stride, operand.col_stride) < 1:
                raise GenerationError(f"GEMM operand in buffer {buf.name} needs offset >= 0 "
                                      "and strides >= 1")
            last = (operand.offset + (rows - 1) * operand.row_stride
                    + (columns - 1) * operand.col_stride)
            if (last + 1) * scalesim_kernel.ELEMENT_BYTES > buf.size:
                raise GenerationError(f"GEMM does not fit buffer {buf.name} ({buf.size} B)")
        self.kernel_gemm = gemm
        if self.accelerator is None:
            return
        size = scalesim_kernel.ELEMENT_BYTES
        for op, name, offset in self.accelerator.records(gemm, self.base_of):
            if op == "READ":
                self.b.read(self.agent, self.base_of[name] + offset, size)
            else:
                self.b.write(self.agent, self.base_of[name] + offset, size)
                if self.named[name].owner is None:
                    self.written.add(name)

    def gemm_lines(self, gemm):
        """The lines a GEMM's operands lie in, and those of C alone."""
        if gemm not in self.lines_of_gemm:
            every, written = set(), set()
            for operand, rows, columns, op in scalesim_kernel.operands(gemm):
                base = self.base_of[operand.buffer]
                lines = {address - address % self.b.line_bytes for address in
                         (base + offset for offset in
                          scalesim_kernel.byte_offsets(operand, rows, columns))}
                every |= lines
                if op == "WRITE":
                    written |= lines
            self.lines_of_gemm[gemm] = (every, written)
        return self.lines_of_gemm[gemm]

    def check_kernel(self):
        """At the next GEMM and at the end of an accelerator phase: the latest
        GEMM's operands must lie in exactly the lines the CPU's kernel touched
        since it began, and C in the lines it wrote (README.md, GEMM markers)."""
        touched = self.kernel_read | self.kernel_written
        if self.kernel_gemm is not None:
            every, written = self.gemm_lines(self.kernel_gemm)
            for what, kernel, expected in (("writes", self.kernel_written, written),
                                           ("touches", touched, every)):
                if kernel != expected:
                    m, n, k, *operands = self.kernel_gemm
                    raise GenerationError(
                        f"GEMM {m} x {n} x {k} on {', '.join(o.buffer for o in operands)}: the "
                        f"kernel {what} {len(kernel)} lines, the GEMM {len(expected)} (they "
                        f"differ first at line 0x{min(kernel ^ expected):x})")
        elif self.accelerator is not None and touched:
            raise GenerationError(f"the accelerator phase from seq {self.phases[-1]['first_seq']} "
                                  "touches buffers before or without a GEMM for SCALE-Sim")
        self.kernel_gemm = None
        self.kernel_read, self.kernel_written = set(), set()

    def close_phase(self):
        if self.agent in self.b.accels:
            self.check_kernel()
        self.phases[-1]["end_seq"] = self.b.next_seq

    def phase(self, agent):
        if self.agent is None:
            self.place()
        else:
            handed = []
            if agent != self.agent and not self.acquire_buffers:
                for buf in self.buffers:
                    if buf.name in self.written:
                        start = buf.base - buf.base % self.b.line_bytes
                        self.b.handoff(self.agent, agent, start,
                                       self.b.round_to_lines(buf.base + buf.size - start))
                        handed.append(buf.name)
                self.written = set()
            self.phases[-1]["handed_over"] = handed
            self.close_phase()
        self.agent = agent
        self.acquired = set()
        self.phases.append({"agent": agent, "first_seq": self.b.next_seq})
        if self.phase_gemm is not None and agent in self.b.accels:
            self.gemm(self.phase_gemm)

    def window(self, edge, name):
        if edge == "BEGIN":
            if self.open_window is not None:
                raise GenerationError(f"window {name} begins inside window "
                                      f"{self.open_window['name']}")
            if any(w["name"] == name for w in self.windows):
                raise GenerationError(f"duplicate window {name}")
            self.open_window = {"name": name, "first_seq": self.b.next_seq}
        else:
            if self.open_window is None or self.open_window["name"] != name:
                raise GenerationError(f"window {name} ends but is not open")
            self.open_window["end_seq"] = self.b.next_seq
            self.windows.append(self.open_window)
            self.open_window = None

    def end(self):
        if self.agent is None:
            raise GenerationError("DGC END before any PHASE")
        if self.open_window is not None:
            raise GenerationError(f"DGC END inside window {self.open_window['name']}")
        self.phases[-1]["handed_over"] = []
        self.close_phase()
        self.ended = True

    def details(self):
        if not self.ended:
            raise GenerationError("log ended without DGC END: the program failed or stopped early")
        return {
            "buffers": [{"name": buf.name, "address": f"0x{buf.start:x}", "bytes": buf.size,
                         "owner": "shared" if buf.owner is None else buf.owner,
                         "base": buf.base} for buf in self.buffers],
            "phases": self.phases,
            "windows": self.windows,
            "filter_statistics": self.stats,
        }


def convert(log, line_bytes, memory_bytes, agent_count, cpu_agents, seed, out=None,
            accelerator=None, phase_gemm=None, acquire_buffers=False):
    """Convert Lackey log lines; return (TraceBuilder, details for the manifest).

    `out` goes to TraceBuilder; `accelerator`, `phase_gemm` and `acquire_buffers`
    to Converter: without `out` the builder keeps the records for render().
    """
    if line_bytes > PAGE_BYTES:
        raise GenerationError(f"line_bytes above {PAGE_BYTES} is not supported")
    builder = TraceBuilder(line_bytes, memory_bytes, MAX_RECORDS, rng_stream(seed, 0),
                           agent_count, cpu_agents, out)
    converter = Converter(builder, accelerator, phase_gemm, acquire_buffers)
    number = 0
    try:
        for number, text in enumerate(log, 1):
            converter.line(text)
        return builder, converter.details()
    except (GenerationError, ValueError) as error:
        raise GenerationError(f"log line {number}: {error}") from error


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def command_version(argv):
    """First line of a tool's version output."""
    process = subprocess.run(argv, capture_output=True, text=True)
    if process.returncode != 0:
        raise GenerationError(f"{' '.join(argv)} failed: {process.stderr.strip()}")
    return process.stdout.splitlines()[0].strip()


def source_identity(program_source, headers=()):
    files = [program_source, *(HERE / header for header in headers),
             HERE / "real_trace.py", HERE / "scalesim_kernel.py",
             GENERATORS / "dgtrace.py", GENERATORS / "generate.py"]
    per_file = {str(p.relative_to(ROOT)): sha256(p.read_bytes()) for p in files}
    aggregate = sha256("".join(f"{n} {h}\n" for n, h in per_file.items()).encode())
    git = {"commit": None, "real_modified": None}
    try:
        def run(*args):
            return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True,
                                  check=True).stdout.strip()
        git["commit"] = run("rev-parse", "HEAD")
        git["real_modified"] = bool(run("status", "--porcelain", "--untracked-files=all", "--",
                                        *per_file))
    except (OSError, subprocess.CalledProcessError):
        pass
    return {"files": per_file, "aggregate_sha256": aggregate, "git": git}


def trace_program(binary, program_args, valgrind, output, convert_log):
    """Run the binary under Lackey; convert_log(log) converts the log from a pipe as it arrives."""
    read_fd, write_fd = os.pipe()
    argv = [valgrind, "--tool=lackey", "--trace-mem=yes", f"--log-fd={write_fd}",
            str(binary), *program_args]
    try:
        process = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=output,
                                   stderr=subprocess.STDOUT, pass_fds=(write_fd,))
    except OSError as error:
        os.close(read_fd)
        raise GenerationError(f"cannot start {valgrind}: {error}") from error
    finally:
        os.close(write_fd)
    error = None
    try:
        with os.fdopen(read_fd, encoding="ascii", errors="replace") as log:
            result = convert_log(log)
    except BaseException as caught:
        error = caught
    try:
        # After a conversion error Valgrind may still be running; stop it.
        status = process.wait(timeout=None if error is None else 1)
    except subprocess.TimeoutExpired:
        process.kill()
        status = process.wait()
    # A program that failed on its own (status > 0) explains a missing DGC END.
    if status > 0 or (status != 0 and error is None):
        raise GenerationError(f"valgrind or the program exited with status {status}") from error
    if error is not None:
        raise error
    return argv, result


def check_inputs(program, pinned, directory):
    """Check the program's downloaded files in `directory` against their pinned
    SHA-256 (README.md, Pinned inputs); return their hashes and sizes."""
    if directory is None:
        if pinned:
            raise GenerationError(f"{program} needs --inputs, a directory with {', '.join(pinned)}")
        return {}
    if not pinned:
        raise GenerationError(f"{program} takes no --inputs")
    details = {}
    for name, digest in pinned.items():
        path = Path(directory) / name
        try:
            data = path.read_bytes()
        except OSError as error:
            raise GenerationError(f"input {path}: {error.strerror}") from error
        if sha256(data) != digest:
            raise GenerationError(f"input {path} has SHA-256 {sha256(data)}, not the pinned "
                                  f"{digest}")
        details[name] = {"sha256": digest, "bytes": len(data)}
    return details


def write_atomic(path, data):
    temporary = path.with_name(f".{path.name}.tmp")
    temporary.write_bytes(data)
    os.replace(temporary, path)


def file_sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as file:
        for chunk in iter(lambda: file.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--program", required=True, choices=sorted(PROGRAMS))
    parser.add_argument("--config", required=True)
    parser.add_argument("--seed", required=True, type=int)
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--scalesim", action="store_true",
                        help="accelerator phases from SCALE-Sim instead of the CPU's kernel")
    parser.add_argument("--inputs", help="directory with the program's pinned downloaded files")
    parser.add_argument("--cc", default="cc")
    parser.add_argument("--valgrind", default="valgrind")
    parser.add_argument("program_args", nargs="*")
    args = parser.parse_args(argv)
    out = Path(args.out_dir).resolve()
    source = HERE / f"{args.program}.c"
    binary, program_out = out / ".program.tmp", out / ".program.out.tmp"
    trace = out / ".trace.tmp"
    try:
        if not 0 <= args.seed < 1 << 32:
            raise GenerationError("seed must be an integer in 0..2^32-1")
        config_bytes = Path(args.config).read_bytes()
        config = generate.load_yaml(args.config, "config")
        geometry = generate.geometry(config)
        agents = generate.agents_of(config)
        region_lines = generate.region_lines_of(config)
        spec = PROGRAMS[args.program]
        if args.scalesim and "scalesim_description" not in spec:
            raise GenerationError(f"--scalesim does not apply to {args.program}: "
                                  "it has no GEMM accelerator phase")
        inputs = check_inputs(args.program, spec.get("inputs", {}), args.inputs)
        include = [] if args.inputs is None else ["-I", str(Path(args.inputs).resolve())]
        out.mkdir(parents=True, exist_ok=True)
        accelerator = phase_gemm = None
        pattern, description = args.program, spec["description"]
        comment = (f"Real program {args.program} traced with Valgrind Lackey; its accelerator "
                   "phases are the CPU running the kernel.")
        if args.scalesim:
            if "gemm" in spec:
                try:
                    phase_gemm = spec["gemm"](args.program_args)
                except (IndexError, ValueError) as error:
                    raise GenerationError(f"--scalesim reads {args.program}'s GEMM size from its "
                                          "first argument") from error
                scalesim_kernel.check_shape(phase_gemm.m, phase_gemm.n, phase_gemm.k)
            accelerator = scalesim_kernel.Accelerator(geometry["line_bytes"], out)
            pattern, description = f"{args.program}_scalesim", spec["scalesim_description"]
            comment = (f"Real program {args.program}: CPU phases traced with Valgrind Lackey, "
                       "accelerator phases SCALE-Sim's DRAM traffic for its GEMM.")
        compile_flags = [*CFLAGS, *include]
        compile_argv = [args.cc, *compile_flags, "-o", str(binary), str(source),
                        *spec.get("libs", ())]
        compiled = subprocess.run(compile_argv, capture_output=True, text=True)
        if compiled.returncode != 0:
            raise GenerationError(f"compile failed:\n{compiled.stderr}")
        with open(program_out, "wb") as output, open(trace, "wb") as trace_file:
            trace_file.write(TraceBuilder.header([
                comment,
                f"real_trace v{VERSION}, seed {args.seed} (write values only); details in "
                "manifest.json.",
            ]))
            tracer_argv, (builder, details) = trace_program(
                binary, args.program_args, args.valgrind, output,
                lambda log: convert(log, geometry["line_bytes"], geometry["memory_bytes"],
                                    *agents, args.seed, trace_file, accelerator, phase_gemm,
                                    spec.get("handoffs") == "acquire_buffer"))
        now = datetime.datetime.now(datetime.timezone.utc)
        manifest = {
            "schema_version": 1,
            "synthetic": False,
            "pattern": pattern,
            "description": description,
            "generator_version": VERSION,
            "seed": args.seed,
            "parameters": {"program_args": args.program_args, "scalesim": args.scalesim},
            "geometry": geometry,
            "agents": {"agent_count": agents[0], "cpu_agents": agents[1]},
            "record_counts": dict(builder.counts),
            "records": builder.next_seq,
            **details,
            "trace_statistics": builder.statistics(region_lines) | builder.agent_statistics(region_lines),
            "program": {
                "name": args.program,
                "source": str(source.relative_to(ROOT)),
                "source_sha256": sha256(source.read_bytes()),
                "binary_sha256": sha256(binary.read_bytes()),
                "compile_argv": [args.cc, *compile_flags, *spec.get("libs", ())],
                "compiler": command_version([args.cc, "--version"]),
                "argv": [args.program, *args.program_args],
                "output_sha256": sha256(program_out.read_bytes()),
                **({"inputs": inputs} if inputs else {}),
            },
            "tracer": {"tool": "valgrind --tool=lackey --trace-mem=yes",
                       "version": command_version([args.valgrind, "--version"]),
                       "argv": tracer_argv},
            "write_values": "seeded random values, each differing from the bytes it replaces; "
                            + ("Lackey and SCALE-Sim record" if args.scalesim else "Lackey records")
                            + " addresses, not data",
            "trace": {"name": "trace", "sha256": file_sha256(trace), "bytes": trace.stat().st_size},
            "config": {"path": args.config, "sha256": sha256(config_bytes)},
            "generator_source": source_identity(source, spec.get("headers", ())),
            "python": platform.python_version(),
            "argv": [sys.argv[0], *(argv if argv is not None else sys.argv[1:])],
            "utc_time": now.isoformat(timespec="seconds"),
        }
        if accelerator is not None:
            manifest["accelerator_model"] = accelerator.details()
        os.replace(binary, out / "program")
        os.replace(program_out, out / "program.out")
        os.replace(trace, out / "trace")
        write_atomic(out / "manifest.json",
                     (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode())
    except (GenerationError, OSError) as error:
        for temporary in (binary, program_out, trace):
            temporary.unlink(missing_ok=True)
        print(f"real_trace: {error}", file=sys.stderr)
        return 1
    print(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
