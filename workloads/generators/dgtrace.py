"""Shared random values, buffer addresses, and operation checks for trace generators.

The builder emits trace v1 (docs/trace-format.md). It only writes traces; the
C++ parser in model/ remains the single trace parser, and generated traces are
validated by replaying them through model_runner. Before adding a record, the builder checks its fields, address alignment,
memory bounds, and the handoff rules described below.
"""

import random

AGENT_COUNT = 2  # fixed by the protocol: CPU 0, accelerator 1
ACCESS_SIZES = (1, 2, 4, 8)


class GenerationError(Exception):
    """Invalid parameters, or a trace that would break a generator rule."""


def rng_stream(seed, index):
    """Independent random stream `index` for a seed.

    Python promises a stable sequence across versions only for random(). The
    expected trace hashes in test_generators.py would catch a change in what we use, and
    every manifest records the Python version.
    """
    return random.Random(f"{seed}/{index}")


def is_pow2(n):
    return n > 0 and n & (n - 1) == 0


class Layout:
    """Places named buffers one after another at `align`-byte boundaries."""

    def __init__(self, memory_bytes, align):
        if not is_pow2(align):
            raise GenerationError(f"buffer_align {align} is not a power of two")
        self.memory_bytes = memory_bytes
        self.align = align
        self.next = 0
        self.buffers = {}

    def alloc(self, name, size):
        if name in self.buffers:
            raise GenerationError(f"duplicate buffer {name}")
        base = -(-self.next // self.align) * self.align
        if size <= 0 or base + size > self.memory_bytes:
            raise GenerationError(
                f"buffer {name} ({size} B at 0x{base:x}) does not fit memory_bytes "
                f"{self.memory_bytes}; use a larger configuration")
        self.buffers[name] = {"base": base, "bytes": size}
        self.next = base + size
        return base


class TraceBuilder:
    """Emits records with consecutive seq, expected READ values, and checks.

    Patterns call read/write/handoff; values come from the builder so patterns
    never handle data. Shadow memory starts at zero, matching
    `initial_memory: zero`.
    """

    def __init__(self, line_bytes, memory_bytes, max_records, value_rng):
        self.line_bytes = line_bytes
        self.memory_bytes = memory_bytes
        self.max_records = max_records
        self.rng = value_rng
        self.records = []
        self.counts = {"READ": 0, "WRITE": 0, "HANDOFF": 0}
        self.memory = {}             # byte address -> byte value (absent = 0)
        self.last_writer = {}        # line address -> agent
        self.write_gen = {}          # line address -> count of writes to it
        self.synced = {}             # (agent, line) -> write_gen seen via HANDOFF
        self.unpublished = set()     # (agent, line) written, no HANDOFF by that agent since
        self.touched = [set() for _ in range(AGENT_COUNT)]  # lines each agent READs or WRITEs

    # Check operations before adding them to the trace.
    def _line(self, addr):
        return addr - addr % self.line_bytes

    def _check_agent(self, agent):
        if not 0 <= agent < AGENT_COUNT:
            raise GenerationError(f"agent {agent} outside 0..{AGENT_COUNT - 1}")

    def _check_access(self, agent, addr, size):
        self._check_agent(agent)
        if size not in ACCESS_SIZES:
            raise GenerationError(f"access size {size} not in {ACCESS_SIZES}")
        if addr % size:
            raise GenerationError(f"address 0x{addr:x} not aligned to size {size}")
        # Natural alignment with size <= 8 <= line_bytes keeps it inside one line.
        if addr < 0 or addr + size > self.memory_bytes:
            raise GenerationError(f"access at 0x{addr:x} size {size} outside memory")

    def _emit(self, op, text):
        if len(self.records) >= self.max_records:
            raise GenerationError(f"trace exceeds max_records {self.max_records}")
        self.counts[op] += 1
        self.records.append(f"{len(self.records)} {text}")

    # -- handoff-validity checker, rule 1 --------------------------------
    def _check_synced(self, agent, addr, op):
        line = self._line(addr)
        writer = self.last_writer.get(line)
        if writer is not None and writer != agent and \
                self.synced.get((agent, line)) != self.write_gen[line]:
            raise GenerationError(
                f"seq {len(self.records)}: agent {agent} {op} line 0x{line:x} last written by "
                f"agent {writer} without a covering HANDOFF {writer}->{agent} since that write")

    def round_to_lines(self, nbytes):
        """`nbytes` rounded up to whole lines, the size of a HANDOFF covering them."""
        return -(-nbytes // self.line_bytes) * self.line_bytes

    # -- shadow memory ---------------------------------------------------
    def peek(self, addr, size):
        return sum(self.memory.get(addr + i, 0) << (8 * i) for i in range(size))

    def last_writer_of(self, addr):
        return self.last_writer.get(self._line(addr))

    # -- operations ------------------------------------------------------
    def read(self, agent, addr, size):
        self._check_access(agent, addr, size)
        self._check_synced(agent, addr, "reads")
        self.touched[agent].add(self._line(addr))
        value = self.peek(addr, size)
        self._emit("READ", f"{agent} READ 0x{addr:x} {size} 0x{value:x} -")
        return value

    def write(self, agent, addr, size, value=None):
        """Write `value` (an unsigned integer that fits `size`), or a random value.

        Random values differ from the bytes they replace, so a copy stale by one
        write never matches. A caller-chosen value (real data, such as a CSR
        index or a computed sum) may equal the old bytes, which weakens that
        guarantee for that write only.
        """
        self._check_access(agent, addr, size)
        self._check_synced(agent, addr, "writes")
        mask = (1 << (8 * size)) - 1
        if value is None:
            old = self.peek(addr, size)
            # Older values can recur (1/2^(8*size) per write).
            value = self.rng.getrandbits(64) & mask
            while value == old:
                value = self.rng.getrandbits(64) & mask
        elif not 0 <= value <= mask:
            raise GenerationError(f"value {value} does not fit {size} bytes")
        for i in range(size):
            self.memory[addr + i] = (value >> (8 * i)) & 0xFF
        line = self._line(addr)
        self.touched[agent].add(line)
        self.last_writer[line] = agent
        self.write_gen[line] = self.write_gen.get(line, 0) + 1
        self.unpublished.add((agent, line))
        self._emit("WRITE", f"{agent} WRITE 0x{addr:x} {size} 0x{value:x} -")

    def rmw(self, agent, addr, size):
        self.read(agent, addr, size)
        self.write(agent, addr, size)

    def handoff(self, producer, consumer, addr, size):
        self._check_agent(producer)
        self._check_agent(consumer)
        if producer == consumer:
            raise GenerationError(f"HANDOFF needs different agents, got {producer}->{consumer}")
        if size <= 0 or addr % self.line_bytes or size % self.line_bytes:
            raise GenerationError(f"HANDOFF 0x{addr:x}+{size} is not line-aligned and nonzero")
        if addr + size > self.memory_bytes:
            raise GenerationError(f"HANDOFF 0x{addr:x}+{size} outside memory")
        lines = range(addr, addr + size, self.line_bytes)
        for line in lines:  # rule 2: consumer must not hold unpublished writes
            if (consumer, line) in self.unpublished:
                raise GenerationError(
                    f"seq {len(self.records)}: HANDOFF {producer}->{consumer} covers line "
                    f"0x{line:x} that agent {consumer} wrote and has not published")
        for line in lines:
            self.unpublished.discard((producer, line))
            if self.last_writer.get(line) == producer:
                self.synced[(consumer, line)] = self.write_gen[line]
        self._emit("HANDOFF", f"{producer} HANDOFF 0x{addr:x} {size} - {consumer}")

    def statistics(self, region_lines):
        """Footprint of the READ and WRITE records (HANDOFFs excluded).

        Regions group `region_lines` consecutive lines, so the region fields
        depend on that run-configuration value, which the trace itself does not.
        "Shared region, no shared line" is where region mode false-invalidates:
        both agents use the region but never the same line.
        """
        both_lines = self.touched[0] & self.touched[1]
        lines_per_region = {}
        for line in self.touched[0] | self.touched[1]:
            region = line // (self.line_bytes * region_lines)
            lines_per_region[region] = lines_per_region.get(region, 0) + 1
        regions = [{line // (self.line_bytes * region_lines) for line in lines}
                   for lines in self.touched]
        regions_both = regions[0] & regions[1]
        regions_with_shared_line = {line // (self.line_bytes * region_lines) for line in both_lines}
        total_lines = sum(lines_per_region.values())
        return {
            "region_lines": region_lines,
            "lines_touched": total_lines,
            "lines_touched_by_agent": [len(t) for t in self.touched],
            "lines_touched_by_both": len(both_lines),
            "regions_touched": len(lines_per_region),
            "regions_touched_by_both": len(regions_both),
            "regions_touched_by_both_without_shared_line": len(regions_both - regions_with_shared_line),
            "mean_lines_per_region": total_lines / len(lines_per_region) if lines_per_region else 0.0,
            "max_lines_per_region": max(lines_per_region.values(), default=0),
        }

    def render(self, comments):
        head = "".join(f"# {c}\n" for c in comments)
        return (head + "DGTRACE 1\n" + "".join(r + "\n" for r in self.records)).encode("ascii")
