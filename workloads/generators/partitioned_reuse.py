"""Synthetic partitioned reuse: private shards that fit the cache, reused over many passes.

Every agent owns a shard: `cpu_shard_bytes` for a CPU, `accel_shard_bytes`
for an accelerator, so each can be sized to its own cache. In each of
`passes` passes an agent does a
read-modify-write of one element of every shard line, in a seeded order that
changes every pass; the agents take turns in chunks of `chunk_lines` lines.
A shard sized to fit its agent's cache (the presets use 0.6-0.8 of it) hits
after the first pass unless the directory evicts its tracking entry. When
all agents' shards together exceed the line table, line mode back-invalidates
lines that are still in use, while one region entry covers several shard
lines. Shrinking the directory until private misses rise is how MGD sized
its directories.

After each pass every agent updates `shared_updates` seeded lines of the
`shared_lines` shared lines (a read-modify-write, like a counter bump or a
partial reduction), then one agent, rotating by pass, reads every shared line.
This sharing recurs every pass on the same lines.

`shared_with_shards` is the layout knob. 0 puts the shared lines in their own
buffer. 1 places shared line i right after the shard of agent i mod (agents),
in the same allocation, so a region can hold one agent's private lines and a
line other agents write.

`present_lines` sets how many lines of each region are used. 0 (with
`region_lines` 0) uses every line of every buffer. P > 0 makes each buffer whole
regions of `region_lines` lines, starting on a region boundary, and uses a seeded
P lines of each region, chosen anew per region so that an agent's lines spread
over all its cache sets (evenly on average; fixed positions would use only P of
every `region_lines` sets). Every shard's and the shared buffer's line count must
then be a multiple of P, and `shared_with_shards` must be 0. `region_lines` must
equal the run configuration's for the regions to fall where described; the trace
is valid with any.

`structure_handoffs` sets the software handoffs. 0: before an agent touches a
shared line another agent wrote last, that writer hands over that one line.
1: before an agent's updates and before the reduction read, every agent with
writes the reader has not seen hands over all the shared lines (each shared
range whole), as a lock over the whole reduction structure would. Hardware
modes ignore HANDOFFs, so both give the same hardware results.

Each buffer starts on its own `buffer_align` block at the offset where the
previous one ended, the first a seeded 0 to `buffer_align` / `line_bytes` - 1
lines in, so the buffers cover the directory's sets evenly, as one packed
allocation would, and no two share a region. With `shared_with_shards` 1 the
shared lines start at an odd line, so a region of two or more lines that holds
the first one also holds the shard's last line.

Every agent, CPU or accelerator, plays the same part. Seeds pick the first
buffer's offset, each pass's order, the shared lines updated, and the elements
written.
"""

from dgtrace import ACCESS_SIZES, GenerationError, is_pow2, rng_stream

VERSION = 2
DESCRIPTION = ("Synthetic partitioned reuse: per-agent shards that fit the cache, "
               "read-modify-written over many passes, plus recurring updates to a few "
               "shared lines and a rotating reduction read.")
PARAMS = ("cpu_shard_bytes", "accel_shard_bytes", "passes", "chunk_lines", "shared_lines", "shared_updates",
          "shared_with_shards", "structure_handoffs", "access_bytes", "region_lines", "present_lines")
CHOICE_STREAM = 1  # random stream for placement, order and targets, separate from write values


def generate(b, layout, p, seed):
    line, size = b.line_bytes, p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("passes", "chunk_lines", "shared_lines"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    for key in ("shared_with_shards", "structure_handoffs"):
        if p[key] not in (0, 1):
            raise GenerationError(f"{key} must be 0 or 1")
    for key in ("cpu_shard_bytes", "accel_shard_bytes"):
        if p[key] <= 0 or p[key] % line:
            raise GenerationError(f"{key} must be a positive multiple of line_bytes")
    if p["shared_updates"] > p["shared_lines"]:
        raise GenerationError("shared_updates must not exceed shared_lines")
    agents = range(b.agent_count)
    shard_bytes = [p["cpu_shard_bytes"] if a in b.cpus else p["accel_shard_bytes"] for a in agents]
    shard_lines = [nbytes // line for nbytes in shard_bytes]
    present, region_lines = p["present_lines"], p["region_lines"]
    if present:
        if not is_pow2(region_lines) or region_lines < 2 or region_lines * line > layout.align:
            raise GenerationError("region_lines must be a power of two from 2 to buffer_align / line_bytes")
        if present > region_lines:
            raise GenerationError("present_lines must not exceed region_lines")
        if p["shared_with_shards"]:
            raise GenerationError("present_lines needs shared_with_shards 0")
        if any(n % present for n in shard_lines + [p["shared_lines"]]):
            raise GenerationError("every shard's line count and shared_lines must be multiples of present_lines")
    elif region_lines:
        raise GenerationError("region_lines must be 0 when present_lines is 0")
    choose = rng_stream(seed, CHOICE_STREAM)
    step = region_lines * line if present else line  # whole regions keep each region's present lines
    first_shift = choose.randrange(layout.align // step) * step

    def used_lines(count):
        """Line offsets of a buffer's `count` used lines from its base."""
        if not present:
            return list(range(count))
        return [r * region_lines + i for r in range(count // present)
                for i in sorted(choose.sample(range(region_lines), present))]

    def span(count):
        return (count // present * region_lines if present else count) * line

    offsets = [used_lines(n) for n in shard_lines]
    shared_of = [[i for i in range(p["shared_lines"]) if i % b.agent_count == a] for a in agents]
    if p["shared_with_shards"]:
        shards = []
        for a in agents:
            shift = layout.packed_shift(first_shift)
            if (shift // line + shard_lines[a]) % 2 == 0:  # first shared line at an odd line
                shift += line
            # A shard that holds shared counters mixes them with its private lines: control.
            shards.append(layout.alloc(f"shard{a}", shard_bytes[a] + len(shared_of[a]) * line,
                                       shift, role="control"))
        shared_addr = {i: shards[a] + shard_bytes[a] + j * line
                       for a in agents for j, i in enumerate(shared_of[a])}
        shared_ranges = [(shards[a] + shard_bytes[a], len(shared_of[a]) * line)
                         for a in agents if shared_of[a]]
    else:
        shards = [layout.alloc(f"shard{a}", span(shard_lines[a]), layout.packed_shift(first_shift), role="private")
                  for a in agents]
        # Counters every agent rewrites, even under whole-buffer handoffs.
        shared = layout.alloc("shared", span(p["shared_lines"]), layout.packed_shift(first_shift),
                              role="control")
        shared_addr = {i: shared + offset * line for i, offset in enumerate(used_lines(p["shared_lines"]))}
        shared_ranges = [(shared, span(p["shared_lines"]))]

    def element(line_addr):
        return line_addr + choose.randrange(line // size) * size

    def use_shared(agent, i):
        """Hand over what `agent` needs before touching shared line i (exact scope)."""
        if not p["structure_handoffs"]:
            b.acquire(agent, shared_addr[i])

    def acquire_shared(agent):
        """Hand over every shared range before a shared phase (structure scope)."""
        if p["structure_handoffs"]:
            for start, length in shared_ranges:
                b.acquire_range(agent, start, length)

    for number in range(p["passes"]):
        orders = {a: choose.sample(range(shard_lines[a]), shard_lines[a]) for a in agents}
        for first in range(0, max(shard_lines), p["chunk_lines"]):
            for agent in agents:
                for index in orders[agent][first:first + p["chunk_lines"]]:
                    b.rmw(agent, element(shards[agent] + offsets[agent][index] * line), size)
        for agent in agents:
            acquire_shared(agent)
            for i in sorted(choose.sample(range(p["shared_lines"]), p["shared_updates"])):
                use_shared(agent, i)
                b.rmw(agent, element(shared_addr[i]), size)
        reducer = number % b.agent_count
        acquire_shared(reducer)
        for i in range(p["shared_lines"]):
            use_shared(reducer, i)
            b.read(reducer, shared_addr[i], size)
