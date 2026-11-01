"""Shared pieces for the synthetic trace generators: PRNG, layout, and builder.

The builder emits trace v1 (docs/trace-format.md). It only writes traces; the
C++ parser in model/ remains the single trace parser, and generated traces are
validated by replaying them through model_runner. Each emitted record passes
an emit-time guard (field ranges, alignment, memory bounds) and the
handoff-validity checker described in
docs/superpowers/plans/2026-10-31-workload-generators.md.
"""

MASK64 = (1 << 64) - 1
ACCESS_SIZES = (1, 2, 4, 8)


class GenerationError(Exception):
    """Invalid parameters, or a trace that would break a generator rule."""


GOLDEN = 0x9E3779B97F4A7C15


def mix64(z):
    """splitmix64 finalizer: a bijection on 64-bit values."""
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
    return z ^ (z >> 31)


class Rng:
    """splitmix64, kept in-repo so old seeds stay reproducible.

    Python's `random` guarantees a stable sequence only for random() with a
    compatible seeder, so it is not used for anything that reaches a trace.
    """

    def __init__(self, state):
        self.state = state & MASK64

    @classmethod
    def stream(cls, seed, index):
        """Independent stream `index` for a 32-bit seed.

        The start state is the finalizer of (index << 32 | seed): distinct for
        every (seed, index) pair and scrambled, so two streams are not shifted
        copies of each other. (A plain seed ^ index * GOLDEN start equals
        seed + GOLDEN for seed 0 and 2^14 other seeds, making stream 1 the value
        stream shifted by one draw.)
        """
        if not 0 <= seed < 1 << 32 or not 0 <= index < 1 << 32:
            raise ValueError("stream() needs a 32-bit seed and index")
        return cls(mix64(index << 32 | seed))

    def next64(self):
        self.state = (self.state + GOLDEN) & MASK64
        return mix64(self.state)

    def below(self, n):
        """Uniform integer in [0, n), by rejection (no modulo bias)."""
        if n <= 0:
            raise ValueError("below() needs n > 0")
        limit = (1 << 64) - ((1 << 64) % n)
        while True:
            x = self.next64()
            if x < limit:
                return x % n


def is_pow2(n):
    return n > 0 and n & (n - 1) == 0


class Layout:
    """Bump allocator placing named buffers at `align`-byte boundaries."""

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

    def __init__(self, line_bytes, memory_bytes, agent_count, max_records, value_rng):
        self.line_bytes = line_bytes
        self.memory_bytes = memory_bytes
        self.agent_count = agent_count
        self.max_records = max_records
        self.rng = value_rng
        self.records = []
        self.counts = {"READ": 0, "WRITE": 0, "HANDOFF": 0}
        self.memory = {}             # byte address -> byte value (absent = 0)
        self.last_writer = {}        # line address -> agent
        self.write_gen = {}          # line address -> count of writes to it
        self.synced = {}             # (agent, line) -> write_gen seen via HANDOFF
        self.unpublished = set()     # (agent, line) written, no HANDOFF by that agent since

    # -- emit-time guard -------------------------------------------------
    def _line(self, addr):
        return addr - addr % self.line_bytes

    def _check_agent(self, agent):
        if not 0 <= agent < self.agent_count:
            raise GenerationError(f"agent {agent} outside 0..{self.agent_count - 1}")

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

    # -- shadow memory ---------------------------------------------------
    def peek(self, addr, size):
        return sum(self.memory.get(addr + i, 0) << (8 * i) for i in range(size))

    def last_writer_of(self, addr):
        return self.last_writer.get(self._line(addr))

    # -- operations ------------------------------------------------------
    def read(self, agent, addr, size):
        self._check_access(agent, addr, size)
        self._check_synced(agent, addr, "reads")
        self._emit("READ", f"{agent} READ 0x{addr:x} {size} 0x{self.peek(addr, size):x} -")

    def write(self, agent, addr, size):
        self._check_access(agent, addr, size)
        self._check_synced(agent, addr, "writes")
        mask = (1 << (8 * size)) - 1
        old = self.peek(addr, size)
        value = self.rng.next64() & mask
        # Differ from the bytes being replaced, so a copy stale by one write
        # never matches. Older values can recur (1/2^(8*size) per write).
        while value == old:
            value = self.rng.next64() & mask
        for i in range(size):
            self.memory[addr + i] = (value >> (8 * i)) & 0xFF
        line = self._line(addr)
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

    def render(self, comments):
        head = "".join(f"# {c}\n" for c in comments)
        return (head + "DGTRACE 1\n" + "".join(r + "\n" for r in self.records)).encode("ascii")
