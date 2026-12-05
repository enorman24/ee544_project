"""Shared random values, buffer addresses, and operation checks for trace generators.

The builder emits trace v1 (docs/trace-format.md). It only writes traces; the
C++ parser in model/ remains the single trace parser, and generated traces are
validated by replaying them through model_runner. Before adding a record, the builder checks its fields, address alignment,
memory bounds, and the handoff rules described below.
"""

import random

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


def block_owner(index, count, parts):
    """Which of `parts` agents owns element `index` of `count` when each owns one
    contiguous, nearly equal block (agent 0 first)."""
    return index * parts // count


def block_range(part, count, parts):
    """The elements 0..count-1 that `block_owner` gives to agent `part`."""
    return range(-(-part * count // parts), -(-(part + 1) * count // parts))


def require_accelerators(b, pattern):
    if not b.accels:
        raise GenerationError(f"pattern {pattern} needs an accelerator, but cpu_agents "
                              f"{len(b.cpus)} equals agent_count")


def indexed_name(name, index, count):
    """Buffer name for member `index` of `count`; a lone member keeps the plain name."""
    return name if count == 1 else f"{name}{index}"


# A buffer's role, which picks its range's coherence policy under a --range-policies map
# (docs/decisions/0021-range-policy.md, Generator roles): no line of a private buffer is used
# by two agents; a control buffer holds synchronization metadata or lines several agents
# rewrite and hand back and forth (an allocation that mixes such lines with others is
# control); every other shared buffer is data.
ROLES = ("private", "data", "control")


class Layout:
    """Places named buffers one after another at `align`-byte boundaries.

    With `builder`, an allocation after the builder's first record is refused, so a
    trace's policy declarations, which precede every record, can cover every buffer.
    """

    def __init__(self, memory_bytes, align, builder=None):
        if not is_pow2(align):
            raise GenerationError(f"buffer_align {align} is not a power of two")
        self.memory_bytes = memory_bytes
        self.align = align
        self.builder = builder
        self.next = 0
        self.buffers = {}
        # Kept beside buffers, whose {base, bytes} entries the manifest records unchanged.
        self.roles = {}

    def alloc(self, name, size, shift=0, role=None):
        """Place `size` bytes `shift` bytes past the next aligned boundary. A seeded
        shift of whole lines moves a buffer relative to region boundaries."""
        if self.builder is not None and self.builder.next_seq:
            raise GenerationError(f"buffer {name} is allocated after the first record")
        if name in self.buffers:
            raise GenerationError(f"duplicate buffer {name}")
        if role is not None and role not in ROLES:
            raise GenerationError(f"buffer {name}: role {role} is not one of {ROLES}")
        base = -(-self.next // self.align) * self.align + shift
        if size <= 0 or base + size > self.memory_bytes:
            raise GenerationError(
                f"buffer {name} ({size} B at 0x{base:x}) does not fit memory_bytes "
                f"{self.memory_bytes}; use a larger configuration")
        self.buffers[name] = {"base": base, "bytes": size}
        if role is not None:
            self.roles[name] = role
        self.next = base + size
        return base

    def packed_shift(self, first_shift):
        """Shift that starts the next buffer, past the next aligned boundary, at the
        offset where the last buffer ended (`first_shift` for the first buffer). Such
        buffers cover the directory sets as evenly as one packed allocation would, yet
        no two share an aligned block, so none share a region."""
        return self.next % self.align if self.buffers else first_shift


class TraceBuilder:
    """Emits records with consecutive seq, expected READ values, and checks.

    Patterns call read/write/handoff; values come from the builder so patterns
    never handle data. Shadow memory starts at zero, matching
    `initial_memory: zero`. Agents 0..cpu_agents-1 are CPUs and the rest
    accelerators, as in the run configuration; patterns choose what each does.

    Without `out`, the builder keeps the records in `records` for render().
    With `out`, a binary file that already holds header(comments), it writes
    each record there as it is built and keeps none, so memory grows with the
    footprint (shadow memory and the handoff checker's per-line state), not the
    trace length. Both give the same bytes.
    """

    def __init__(self, line_bytes, memory_bytes, max_records, value_rng,
                 agent_count=2, cpu_agents=1, out=None):
        self.agent_count = agent_count
        self.cpus = tuple(range(cpu_agents))
        self.accels = tuple(range(cpu_agents, agent_count))
        self.line_bytes = line_bytes
        self.memory_bytes = memory_bytes
        self.max_records = max_records
        self.rng = value_rng
        self.out = out
        self.records = [] if out is None else None
        self.next_seq = 0            # records built so far
        self.counts = {"READ": 0, "WRITE": 0, "HANDOFF": 0}
        self.memory = {}             # byte address -> byte value (absent = 0)
        self.last_writer = {}        # line address -> agent
        self.write_gen = {}          # line address -> count of writes to it
        self.synced = {}             # (agent, line) -> write_gen seen via HANDOFF
        self.unpublished = set()     # (agent, line) written, no HANDOFF by that agent since
        self.touched = [set() for _ in range(agent_count)]  # lines each agent READs or WRITEs

    # Check operations before adding them to the trace.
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
        if self.next_seq >= self.max_records:
            raise GenerationError(f"trace exceeds max_records {self.max_records}")
        self.counts[op] += 1
        record = f"{self.next_seq} {text}"
        self.next_seq += 1
        if self.out is None:
            self.records.append(record)
        else:
            self.out.write(record.encode("ascii") + b"\n")

    # -- handoff-validity checker, rule 1 --------------------------------
    def _check_synced(self, agent, addr, op):
        line = self._line(addr)
        writer = self.last_writer.get(line)
        if writer is not None and writer != agent and \
                self.synced.get((agent, line)) != self.write_gen[line]:
            raise GenerationError(
                f"seq {self.next_seq}: agent {agent} {op} line 0x{line:x} last written by "
                f"agent {writer} without a covering HANDOFF {writer}->{agent} since that write")

    def round_to_lines(self, nbytes):
        """`nbytes` rounded up to whole lines, the size of a HANDOFF covering them."""
        return -(-nbytes // self.line_bytes) * self.line_bytes

    def partition(self, base, nbytes, parts):
        """Split `nbytes` at `base` into `parts` (start, length) slices of whole lines.

        Slice i belongs to agent i of a group. Lengths differ by at most one
        line, longer slices first; a slice is empty (length 0) when there are
        fewer lines than parts.
        """
        lines, extra = divmod(nbytes // self.line_bytes, parts)
        slices, start = [], base
        for i in range(parts):
            length = (lines + (i < extra)) * self.line_bytes
            slices.append((start, length))
            start += length
        return slices

    def acquire(self, agent, addr):
        """Before `agent` touches the line of `addr`: if another agent wrote it last
        and has not handed that write over to `agent`, hand it over now, as a lock
        release/acquire would."""
        line = self._line(addr)
        writer = self.last_writer.get(line)
        if writer is not None and writer != agent and \
                self.synced.get((agent, line)) != self.write_gen[line]:
            self.handoff(writer, agent, line, self.line_bytes)

    def acquire_range(self, agent, addr, nbytes):
        """Structure-scope `acquire`: before `agent` uses a structure (a buffer or a
        queue) at [addr, addr + nbytes), every other agent that wrote a line of it
        that `agent` has not seen hands over the whole range, as software that
        flushes and invalidates a whole structure at each lock handoff would.

        Rule 2 holds if every touch of the structure follows an acquire_range of it:
        an agent's writes there are then published to the next agent that acquires
        it, before that agent can hand anything back.
        """
        writers = set()
        for line in range(addr, addr + nbytes, self.line_bytes):
            writer = self.last_writer.get(line)
            if writer is not None and writer != agent and \
                    self.synced.get((agent, line)) != self.write_gen[line]:
                writers.add(writer)
        for writer in sorted(writers):
            self.handoff(writer, agent, addr, nbytes)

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
                    f"seq {self.next_seq}: HANDOFF {producer}->{consumer} covers line "
                    f"0x{line:x} that agent {consumer} wrote and has not published")
        for line in lines:
            self.unpublished.discard((producer, line))
            if self.last_writer.get(line) == producer:
                self.synced[(consumer, line)] = self.write_gen[line]
        self._emit("HANDOFF", f"{producer} HANDOFF 0x{addr:x} {size} - {consumer}")

    def agents_of_line(self):
        """Map from each touched line to the set of agents that touched it."""
        agents_of_line = {}
        for agent, lines in enumerate(self.touched):
            for line in lines:
                agents_of_line.setdefault(line, set()).add(agent)
        return agents_of_line

    def statistics(self, region_lines):
        """Footprint of the READ and WRITE records (HANDOFFs excluded).

        Regions group `region_lines` consecutive lines, so the region fields
        depend on that run-configuration value, which the trace itself does not.
        "Both" means two or more agents. "Shared region, no shared line" is where
        region mode false-invalidates: several agents use the region but no line
        in it is used by more than one.
        """
        region_bytes = self.line_bytes * region_lines
        agents_of_line = self.agents_of_line()
        lines_per_region, agents_of_region, regions_with_shared_line = {}, {}, set()
        for line, agents in agents_of_line.items():
            region = line // region_bytes
            lines_per_region[region] = lines_per_region.get(region, 0) + 1
            agents_of_region.setdefault(region, set()).update(agents)
            if len(agents) > 1:
                regions_with_shared_line.add(region)
        regions_both = {r for r, agents in agents_of_region.items() if len(agents) > 1}
        total_lines = len(agents_of_line)
        return {
            "region_lines": region_lines,
            "lines_touched": total_lines,
            "lines_touched_by_agent": [len(t) for t in self.touched],
            "lines_touched_by_both": sum(len(a) > 1 for a in agents_of_line.values()),
            "regions_touched": len(lines_per_region),
            "regions_touched_by_both": len(regions_both),
            "regions_touched_by_both_without_shared_line": len(regions_both - regions_with_shared_line),
            "mean_lines_per_region": total_lines / len(lines_per_region) if lines_per_region else 0.0,
            "max_lines_per_region": max(lines_per_region.values(), default=0),
        }

    def agent_statistics(self, region_lines):
        """How many agents touch each line and region, for runs with more than two agents.

        The `*_by_agent_count` lists have `agent_count` entries; entry i is the
        number of lines (regions) touched by exactly i + 1 agents.
        """
        region_bytes = self.line_bytes * region_lines
        agents_of_line, agents_of_region = self.agents_of_line(), {}
        for line, agents in agents_of_line.items():
            agents_of_region.setdefault(line // region_bytes, set()).update(agents)

        def by_count(groups):
            counts = [0] * self.agent_count
            for agents in groups.values():
                counts[len(agents) - 1] += 1
            return counts

        lines_by_count, regions_by_count = by_count(agents_of_line), by_count(agents_of_region)
        return {
            "agent_count": self.agent_count,
            "cpu_agents": len(self.cpus),
            "regions_touched_by_agent": [
                len({line // region_bytes for line in lines}) for lines in self.touched],
            "lines_touched_by_agent_count": lines_by_count,
            "regions_touched_by_agent_count": regions_by_count,
            "lines_touched_by_more_than_one_agent": sum(lines_by_count[1:]),
            "regions_touched_by_more_than_one_agent": sum(regions_by_count[1:]),
        }

    @staticmethod
    def header(comments):
        """The bytes before the first record: comment lines, then `DGTRACE 1`."""
        return ("".join(f"# {c}\n" for c in comments) + "DGTRACE 1\n").encode("ascii")

    def render(self, comments, declarations=()):
        """The trace bytes: the header, the (address, size, policy) policy declarations
        (docs/trace-format.md, Policy declarations), then the records."""
        if self.out is not None:
            raise GenerationError("render() needs a builder without `out`; its records are in the file")
        policies = "".join(f"POLICY 0x{address:x} {size} {policy}\n" for address, size, policy in declarations)
        return (self.header(comments) + policies.encode("ascii")
                + "".join(r + "\n" for r in self.records).encode("ascii"))
