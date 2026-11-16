#!/usr/bin/env python3
"""Trace a real program under Valgrind Lackey and convert it to trace v1.

usage: real_trace.py --program NAME --config RUN.yml --seed N --out-dir DIR
                     [--scalesim] [--cc CC] [--valgrind VALGRIND] -- PROGRAM_ARGS...

Compiles workloads/real/NAME.c, runs it under `valgrind --tool=lackey
--trace-mem=yes` with the log on a pipe (it is never stored), converts the log
as it streams, and writes `trace`, `manifest.json` (`synthetic: false`), the
binary `program` and its output `program.out` into DIR. With --scalesim, each
accelerator phase is SCALE-Sim's DRAM traffic for the program's GEMM instead of
the CPU running the kernel (scalesim_kernel.py). README.md gives the marker,
placement, HANDOFF and SCALE-Sim rules. The converted trace goes through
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
sys.path.insert(0, str(GENERATORS))

import generate  # noqa: E402
from dgtrace import GenerationError, TraceBuilder, rng_stream  # noqa: E402
import scalesim_kernel  # noqa: E402

VERSION = 1
# Placement keeps each address's offset in its page (README.md, Buffer placement).
PAGE_BYTES = 4096
# The trace format's seq limit; TraceBuilder writes records as it builds them.
MAX_RECORDS = 1 << 32
CFLAGS = ("-O2", "-g")
DESCRIPTIONS = {
    "gemm_pipeline": "CPU writes A and B, the kernel (run on the CPU, labeled accelerator) "
                     "computes C = A x B, the CPU reduces C; repeated per batch",
}
# For --scalesim: the GEMM (M, N, K) that each accelerator phase runs, from the
# program's arguments, and the description.
SCALESIM_PROGRAMS = {
    "gemm_pipeline": (lambda args: (int(args[0]),) * 3,
                      "CPU writes A and B, SCALE-Sim's systolic array computes C = A x B (its "
                      "DRAM traffic stands in for the kernel), the CPU reduces C; repeated per batch"),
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

    With `kernel`, a list of (op, buffer name, byte offset), each accelerator
    phase is those records instead of the accesses Lackey logs in it.
    """

    def __init__(self, builder, kernel=None):
        self.b = builder
        self.kernel = kernel
        self.buffers = []        # in table order
        self.by_start = []       # sorted by real address
        self.starts = []
        self.agent = None        # running agent; None before the first PHASE
        self.written = set()     # names of shared buffers written since the last handoff
        self.phases = []
        self.windows = []
        self.open_window = None
        self.ended = False
        self.stats = {"instruction_fetches": 0, "accesses_in_buffers": 0,
                      "accesses_outside_buffers": 0, "accesses_after_end": 0,
                      "split_accesses": 0}
        if kernel is not None:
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
        if any(buf.name == name for buf in self.buffers):
            raise GenerationError(f"duplicate buffer {name}")
        if not size.isdigit() or int(size) == 0:
            raise GenerationError(f"buffer {name} size {size} is not a positive integer")
        owner = None if owner == "shared" else self.agent_number(owner)
        self.buffers.append(Buffer(name, int(address, 16), int(size), owner))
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
            previous = buf

    def access(self, kind, addr, size):
        if self.ended:
            # Teardown, such as free() reusing a buffer for its own lists.
            self.stats["accesses_after_end"] += 1
            return
        if self.kernel is not None and self.agent in self.b.accels:
            # The kernel the CPU runs here; SCALE-Sim's records stand in for it.
            self.stats["accelerator_accesses_replaced"] += 1
            return
        i = bisect.bisect_right(self.starts, addr) - 1
        buf = self.by_start[i] if i >= 0 and addr < self.by_start[i].end else None
        if buf is None:
            following = self.by_start[i + 1] if i + 1 < len(self.by_start) else None
            if following is not None and addr + size > following.start:
                raise GenerationError(f"access 0x{addr:x} size {size} straddles the start "
                                      f"of buffer {following.name}")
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

    def emit_kernel(self):
        """SCALE-Sim's records for the accelerator phase just begun."""
        named = {buf.name: buf for buf in self.buffers}
        size = scalesim_kernel.ELEMENT_BYTES
        for op, name, offset in self.kernel:
            buf = named.get(name)
            if buf is None:
                raise GenerationError(f"SCALE-Sim's stream needs buffer {name}, which the "
                                      "program does not declare")
            if offset + size > buf.size:
                raise GenerationError(f"SCALE-Sim's GEMM does not fit buffer {name} "
                                      f"({buf.size} B)")
            if buf.owner is not None and buf.owner != self.agent:
                raise GenerationError(f"agent {self.agent} accesses buffer {name}, "
                                      f"private to agent {buf.owner}")
            if op == "READ":
                self.b.read(self.agent, buf.base + offset, size)
            else:
                self.b.write(self.agent, buf.base + offset, size)
                if buf.owner is None:
                    self.written.add(name)

    def close_phase(self):
        self.phases[-1]["end_seq"] = self.b.next_seq

    def phase(self, agent):
        if self.agent is None:
            self.place()
        else:
            handed = []
            if agent != self.agent:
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
        self.phases.append({"agent": agent, "first_seq": self.b.next_seq})
        if self.kernel is not None and agent in self.b.accels:
            self.emit_kernel()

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


def convert(log, line_bytes, memory_bytes, agent_count, cpu_agents, seed, out=None, kernel=None):
    """Convert Lackey log lines; return (TraceBuilder, details for the manifest).

    `out` and `kernel` go to TraceBuilder and Converter: without `out` the
    builder keeps the records for render().
    """
    if line_bytes > PAGE_BYTES:
        raise GenerationError(f"line_bytes above {PAGE_BYTES} is not supported")
    builder = TraceBuilder(line_bytes, memory_bytes, MAX_RECORDS, rng_stream(seed, 0),
                           agent_count, cpu_agents, out)
    converter = Converter(builder, kernel)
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


def source_identity(program_source):
    files = [program_source, HERE / "real_trace.py", HERE / "scalesim_kernel.py",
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
    parser.add_argument("--program", required=True, choices=sorted(DESCRIPTIONS))
    parser.add_argument("--config", required=True)
    parser.add_argument("--seed", required=True, type=int)
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--scalesim", action="store_true",
                        help="accelerator phases from SCALE-Sim instead of the CPU's kernel")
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
        out.mkdir(parents=True, exist_ok=True)
        kernel = accelerator_model = None
        pattern, description = args.program, DESCRIPTIONS[args.program]
        comment = (f"Real program {args.program} traced with Valgrind Lackey; its accelerator "
                   "phases are the CPU running the kernel.")
        if args.scalesim:
            if args.program not in SCALESIM_PROGRAMS:
                raise GenerationError(f"--scalesim does not know {args.program}'s GEMM")
            gemm_of, description = SCALESIM_PROGRAMS[args.program]
            try:
                m, n, k = gemm_of(args.program_args)
            except (IndexError, ValueError) as error:
                raise GenerationError(f"--scalesim reads {args.program}'s GEMM size from its "
                                      "first argument") from error
            kernel, accelerator_model = scalesim_kernel.run(m, n, k, geometry["line_bytes"], out)
            pattern = f"{args.program}_scalesim"
            comment = (f"Real program {args.program}: CPU phases traced with Valgrind Lackey, "
                       "accelerator phases SCALE-Sim's DRAM traffic for its GEMM.")
        compile_argv = [args.cc, *CFLAGS, "-o", str(binary), str(source)]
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
                                    *agents, args.seed, trace_file, kernel))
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
                "compile_argv": [args.cc, *CFLAGS],
                "compiler": command_version([args.cc, "--version"]),
                "argv": [args.program, *args.program_args],
                "output_sha256": sha256(program_out.read_bytes()),
            },
            "tracer": {"tool": "valgrind --tool=lackey --trace-mem=yes",
                       "version": command_version([args.valgrind, "--version"]),
                       "argv": tracer_argv},
            "write_values": "seeded random values, each differing from the bytes it replaces; "
                            + ("Lackey and SCALE-Sim record" if args.scalesim else "Lackey records")
                            + " addresses, not data",
            "trace": {"name": "trace", "sha256": file_sha256(trace), "bytes": trace.stat().st_size},
            "config": {"path": args.config, "sha256": sha256(config_bytes)},
            "generator_source": source_identity(source),
            "python": platform.python_version(),
            "argv": [sys.argv[0], *(argv if argv is not None else sys.argv[1:])],
            "utc_time": now.isoformat(timespec="seconds"),
        }
        if accelerator_model is not None:
            manifest["accelerator_model"] = accelerator_model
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
