"""Adversarial synthetic patterns, each built to make one directory mode lose to line mode.

These are stress cases, not workloads: compare reports them separately and
leaves them out of every cross-workload number. `target` picks the case (an
integer, because preset values are integers):

- 0, region false sharing (loses in region mode): each region is shared by
  its owner and one partner, each other agent taking a contiguous block of the
  owner's regions. The owner
  uses a seeded half of the region's lines and the partner the other half, so
  no line is shared. In each of `passes` passes, region by region in a seeded
  order, the owner and then the partner read-modify-write one element of each
  of their lines. A region
  entry tracks the region as a whole, so each partner write invalidates the
  owner's lines and each owner write the partner's: false-invalidation
  misses on every pass, where line mode hits.
- 1, split storm (loses in dual mode): each pass, every owner
  read-modify-writes every line of its regions, then every other agent reads
  one line of each of those regions, a different line per reader, rotating
  by pass. Every read splits a line out of the owner's region entry, so after
  region_lines / (agents - 1) passes every line wants a line entry; the
  presets size that above dual's line table and below line mode's at x1, so
  dual keeps replacing line entries the owner still uses
  (`split_replacement` misses) while line mode tracks everything.
- 2, sparse regions (loses in sectored region mode): each owned region holds
  one used line, every (region_lines + 1)-th line of the owner's buffer.
  Each pass the owner read-modify-writes its used lines. A sectored region
  entry pays for a sharer mask on every line of its region, so here it spends
  region_lines lines' worth of bits to track one line; the presets use more
  regions than sectored mode has entries at x1 and fewer lines than line
  mode has line entries. The odd stride
  spreads the used lines evenly over every power-of-two set count.

Every agent owns `cpu_regions` (a CPU) or `accel_regions` (an accelerator)
regions of `region_lines` lines, in its own buffer: targets 0 and 1 use whole
regions, target 2 a buffer of `regions` * (`region_lines` + 1) lines. Each
buffer follows `Layout.packed_shift`, the first a seeded whole number of
regions past an aligned boundary. `region_lines` must equal the run
configuration's for the target to work; the trace is valid with any.

Only target 1 shares lines. `structure_handoffs` sets its software handoffs:
0, the owner hands over the line before each read; 1, the whole region.
Readers never write. Targets 0 and 2 need no handoffs and accept either value.
Seeds pick the offset, the pass orders, the rotation's starting lines and
the elements written.
"""

from dgtrace import ACCESS_SIZES, GenerationError, block_owner, is_pow2, rng_stream

VERSION = 1
DESCRIPTION = ("An adversarial synthetic pattern, not a workload: target 0 region false "
               "sharing (two agents write different lines of each region in turn), 1 split "
               "storm (every agent reads one line of each other agent's regions), 2 sparse "
               "regions (one used line per region).")
PARAMS = ("target", "region_lines", "cpu_regions", "accel_regions", "passes",
          "structure_handoffs", "access_bytes")
CHOICE_STREAM = 1  # random stream for placement, order and rotation, separate from write values
REGION_FALSE_SHARING, SPLIT_STORM, SPARSE_REGIONS = 0, 1, 2


def generate(b, layout, p, seed):
    line, size, region_lines, target = b.line_bytes, p["access_bytes"], p["region_lines"], p["target"]
    if target not in (REGION_FALSE_SHARING, SPLIT_STORM, SPARSE_REGIONS):
        raise GenerationError("target must be 0 (region false sharing), 1 (split storm) or "
                              "2 (sparse regions)")
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if not is_pow2(region_lines) or region_lines < 2 or region_lines * line > layout.align:
        raise GenerationError("region_lines must be a power of two from 2 to buffer_align / line_bytes")
    for key in ("cpu_regions", "accel_regions", "passes"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["structure_handoffs"] not in (0, 1):
        raise GenerationError("structure_handoffs must be 0 or 1")
    region_bytes = region_lines * line
    agents = range(b.agent_count)
    choose = rng_stream(seed, CHOICE_STREAM)
    first_shift = choose.randrange(layout.align // region_bytes) * region_bytes
    stride = (region_lines + 1) * line if target == SPARSE_REGIONS else region_bytes

    regions = {}  # owner -> base address of each of its regions (target 2: of each used line)
    for a in agents:
        count = p["cpu_regions"] if a in b.cpus else p["accel_regions"]
        # Only the split storm shares lines; the other targets' regions are each one agent's.
        base = layout.alloc(f"regions{a}", count * stride, layout.packed_shift(first_shift),
                            role="data" if target == SPLIT_STORM else "private")
        regions[a] = [base + j * stride for j in range(count)]

    def element(line_addr):
        return line_addr + choose.randrange(line // size) * size

    if target == REGION_FALSE_SHARING:
        # Partners take contiguous blocks of regions and seeded halves of each: every
        # k-th region, or even and odd lines, would put an agent's lines in a fraction
        # of its cache sets.
        turns = []  # per region: (agent, its lines), owner first, in pass order
        for owner in agents:
            others = [a for a in agents if a != owner]
            for j, region in enumerate(regions[owner]):
                order = [region + i * line for i in choose.sample(range(region_lines), region_lines)]
                half = region_lines // 2
                partner = others[block_owner(j, len(regions[owner]), len(others))]
                turns.append([(owner, order[:half]), (partner, order[half:])])
        choose.shuffle(turns)
        for _ in range(p["passes"]):
            for turn in turns:
                for agent, lines in turn:
                    for addr in lines:
                        b.rmw(agent, element(addr), size)
    elif target == SPLIT_STORM:
        orders = {a: choose.sample([r + i * line for r in regions[a] for i in range(region_lines)],
                                   len(regions[a]) * region_lines) for a in agents}
        start = {r: choose.randrange(region_lines) for a in agents for r in regions[a]}
        for number in range(p["passes"]):
            for owner in agents:
                for addr in orders[owner]:
                    b.rmw(owner, element(addr), size)
                readers = [a for a in agents if a != owner]
                for region in regions[owner]:
                    for rank, reader in enumerate(readers):
                        addr = region + (start[region] + rank + number * len(readers)) % region_lines * line
                        if p["structure_handoffs"]:
                            b.acquire_range(reader, region, region_bytes)
                        else:
                            b.acquire(reader, addr)
                        b.read(reader, element(addr), size)
    else:
        orders = {a: choose.sample(regions[a], len(regions[a])) for a in agents}
        for _ in range(p["passes"]):
            for a in agents:
                for addr in orders[a]:
                    b.rmw(a, element(addr), size)
