"""Synthetic phase reclaim: private regions that other agents read in a few lines, then reclaimed.

Every agent owns `cpu_regions` (a CPU) or `accel_regions` (an accelerator)
regions of `region_lines` lines, in its own buffer starting on a region
boundary. Each of `phases` phases has three steps:

1. Private reuse: `passes` passes in which every owner read-modify-writes one
   element of every line of its regions, in a seeded order (the first pass of
   phase 0 writes them).
2. Splits: for each owner, one other agent per region reads `split_lines`
   lines of that region. The other agents take contiguous blocks of the
   owner's regions, and the blocks rotate among them by phase.
   In dual mode each read finds the line in the owner's region entry and
   splits it out into a line entry.
3. Reclaim: the owner read-modify-writes the lines just read. The write
   invalidates the reader's copy, so each line entry names only the owner,
   while the owner's region entry still tracks the region's other lines.

The next phase's passes hit, and its splits read other lines: a seeded order
per region rotates `split_lines` new lines into each phase, skipping the
order's first line, which is never split, so every region entry keeps a
present line. Reclaimed line entries stay valid while the owner caches the
line, so they pile up until a split needs their slot in the line table. That
pressure is what lets lazy merge act (decisions/0009-mgd-dual-variant.md
row 7): the victim's only sharer owns the region's published entry, so the
directory folds it back into a presence bit without a probe, where plain dual
probes the owner, which then misses on its next pass (`split_replacement`).
The presets size the line entries that can pile up (every line but one per
region) above dual's line table at x1 and the caches below their capacity.

`structure_handoffs` sets the software handoffs. 0: the owner hands over each
line before the reader reads it. 1: the owner hands over the whole region.
Readers never write, so nothing is handed back before the reclaim. Hardware
modes ignore HANDOFFs, so both give the same hardware results.

`region_lines` must equal the run configuration's `region_lines` for the
splits to fall where described; the trace is valid with any. The buffers
follow `Layout.packed_shift`, the first a seeded whole number of regions past
an aligned boundary. Every agent plays the same part. Seeds pick that offset,
the pass order, the split lines and the elements written.
"""

from dgtrace import ACCESS_SIZES, GenerationError, block_owner, is_pow2, rng_stream

VERSION = 1
DESCRIPTION = ("A synthetic phase reclaim: each agent's private regions are read in a few "
               "lines by other agents (splits), then reclaimed by the owner and reused "
               "privately for many passes, under line-table pressure.")
PARAMS = ("region_lines", "cpu_regions", "accel_regions", "phases", "passes", "split_lines",
          "structure_handoffs", "access_bytes")
CHOICE_STREAM = 1  # random stream for placement, order and split lines, separate from write values


def generate(b, layout, p, seed):
    line, size, region_lines = b.line_bytes, p["access_bytes"], p["region_lines"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if not is_pow2(region_lines) or region_lines < 2 or region_lines * line > layout.align:
        raise GenerationError("region_lines must be a power of two from 2 to buffer_align / line_bytes")
    for key in ("cpu_regions", "accel_regions", "phases", "passes"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if not 1 <= p["split_lines"] < region_lines:
        raise GenerationError("split_lines must be from 1 to region_lines - 1")
    if p["structure_handoffs"] not in (0, 1):
        raise GenerationError("structure_handoffs must be 0 or 1")
    region_bytes = region_lines * line
    agents = range(b.agent_count)
    choose = rng_stream(seed, CHOICE_STREAM)
    first_shift = choose.randrange(layout.align // region_bytes) * region_bytes

    regions = {}  # owner -> base address of each of its regions
    for a in agents:
        count = p["cpu_regions"] if a in b.cpus else p["accel_regions"]
        # Other agents read a few lines of each region, so the regions are shared data.
        base = layout.alloc(f"regions{a}", count * region_bytes, layout.packed_shift(first_shift), role="data")
        regions[a] = [base + j * region_bytes for j in range(count)]
    pass_order = {a: choose.sample([r + i * line for r in regions[a] for i in range(region_lines)],
                                   len(regions[a]) * region_lines) for a in agents}
    split_order = {r: choose.sample(range(region_lines), region_lines)
                   for a in agents for r in regions[a]}

    def element(line_addr):
        return line_addr + choose.randrange(line // size) * size

    for phase in range(p["phases"]):
        for _ in range(p["passes"]):
            for a in agents:
                for addr in pass_order[a]:
                    b.rmw(a, element(addr), size)
        for owner in agents:
            others = [a for a in agents if a != owner]
            reclaim = []
            for j, region in enumerate(regions[owner]):
                # Contiguous blocks of regions per reader: every k-th region would put
                # the reader's copies in a fraction of its cache sets.
                block = block_owner(j, len(regions[owner]), len(others))
                reader = others[(block + phase) % len(others)]
                order = split_order[region]
                lines = [region + order[1 + (phase * p["split_lines"] + i) % (region_lines - 1)] * line
                         for i in range(p["split_lines"])]
                if p["structure_handoffs"]:
                    b.acquire_range(reader, region, region_bytes)
                for addr in lines:
                    if not p["structure_handoffs"]:
                        b.acquire(reader, addr)
                    b.read(reader, element(addr), size)
                reclaim += lines
            for addr in reclaim:
                b.rmw(owner, element(addr), size)
