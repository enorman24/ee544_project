"""Synthetic LLM serving with a paged KV cache whose blocks change owner.

The KV cache is a pool of `pool_blocks` blocks of `block_lines` lines, one
line per token, as in vLLM's paged attention. `sequences` sequence slots are
active at once. Each sequence has a server agent: an accelerator, or a CPU
that runs its attention on KV kept in place in host memory (the in-place
offload a coherent link such as GH200's allows). A new sequence draws a
length from `min_tokens` to `max_tokens`, takes blocks from a last-in,
first-out free list as it grows, writes half its length as prefill, and
decodes one token per step until it reaches its length; then its blocks
return to the free list, and the next sequence in that slot reuses them,
possibly on another agent. Every `migrate_every` steps (0: never) one seeded
active sequence moves between a CPU and an accelerator, and its new server
keeps using its blocks in place. Both ways, KV blocks change owner.

Each step the scheduler CPU writes every active sequence's control line
(token ids and block table, broadcast every step). Every server reads the
control lines of its sequences, reads their whole KV, appends one token, and
writes the sequence's line in its own output array; the scheduler reads the
outputs. Each accelerator also streams `weight_lines_per_step` lines of a
`weight_lines` weight buffer in turn (written once by CPU 0); this keeps
weight streaming present but small, so the per-step KV reread set can fit the
cache.

`cpu_percent` of new sequences are served by a CPU, the rest by an
accelerator; within a role, servers go round-robin. CPU (step mod C) is the
scheduler of each step.

`structure_handoffs` sets the software handoffs. 0: before a server or the
scheduler touches a line another agent wrote last, that writer hands over
that one line. 1: the scheduler hands the whole control array to every
server each step, a server hands its whole output array to the scheduler, and
a block changes owner as a whole block, as software flushing whole buffers
would.

Each buffer starts on its own `buffer_align` block at the offset where the
previous one ended, so the buffers cover the directory's sets evenly and no two
share a region. The pool comes first, a seeded whole number of blocks in, so
every block stays aligned to its own size.

Seeds pick sequence lengths, servers, migrations, the pool's offset, the free
list's initial order (so block addresses), and the elements written.
Simplifications: no layers or attention math; a sequence's prefill is written
by its server without reading weights; values are random.
"""

from dgtrace import ACCESS_SIZES, GenerationError, require_accelerators, rng_stream

VERSION = 2
DESCRIPTION = ("Synthetic paged-KV LLM serving: sequences on CPUs or accelerators read "
               "and append KV blocks from a shared pool; blocks change owner through "
               "reuse and migration; a scheduler CPU writes per-step control lines.")
PARAMS = ("block_lines", "pool_blocks", "sequences", "min_tokens", "max_tokens", "steps",
          "cpu_percent", "migrate_every", "weight_lines", "weight_lines_per_step",
          "structure_handoffs", "access_bytes")
CHOICE_STREAM = 1  # random stream for lengths, servers, migrations and placement


def generate(b, layout, p, seed):
    require_accelerators(b, "llm_serve_paged")
    line, size = b.line_bytes, p["access_bytes"]
    cpus, accels = b.cpus, b.accels
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("block_lines", "sequences", "min_tokens", "steps", "weight_lines"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["structure_handoffs"] not in (0, 1):
        raise GenerationError("structure_handoffs must be 0 or 1")
    if not 2 <= p["min_tokens"] <= p["max_tokens"]:
        raise GenerationError("tokens must satisfy 2 <= min_tokens <= max_tokens")
    if p["cpu_percent"] > 100 or p["weight_lines_per_step"] > p["weight_lines"]:
        raise GenerationError("cpu_percent must be at most 100 and weight_lines_per_step "
                              "at most weight_lines")
    blocks_per_sequence = -(-p["max_tokens"] // p["block_lines"])
    if p["pool_blocks"] < p["sequences"] * blocks_per_sequence:
        raise GenerationError("pool_blocks must hold sequences * ceil(max_tokens / block_lines)")
    block_bytes = p["block_lines"] * line
    structure = p["structure_handoffs"]
    choose = rng_stream(seed, CHOICE_STREAM)
    first_shift = choose.randrange(max(1, layout.align // block_bytes)) * block_bytes
    # Bulk KV blocks that migrate whole.
    pool = layout.alloc("kv_pool", p["pool_blocks"] * block_bytes, first_shift, role="data")
    # Token ids and the block table.
    control = layout.alloc("control", p["sequences"] * line, layout.packed_shift(first_shift), role="control")
    outputs = {agent: layout.alloc(f"out{agent}", p["sequences"] * line,
                                   layout.packed_shift(first_shift), role="data")
               for agent in range(b.agent_count)}
    weights = layout.alloc("weights", p["weight_lines"] * line, layout.packed_shift(first_shift), role="data")
    free = [pool + i * block_bytes for i in choose.sample(range(p["pool_blocks"]),
                                                           p["pool_blocks"])]

    turns = {"cpu": 0, "accel": 0}

    def next_server(role):
        group = cpus if role == "cpu" else accels
        turns[role] += 1
        return group[(turns[role] - 1) % len(group)]

    def token_line(seq, token):
        return seq["blocks"][token // p["block_lines"]] + token % p["block_lines"] * line

    def take_line(agent, addr):
        if not structure:
            b.acquire(agent, addr)

    def take_blocks(agent, seq):
        if structure:
            for block in seq["blocks"]:
                b.acquire_range(agent, block, block_bytes)

    def append(seq, count):
        """The server writes `count` new tokens, taking blocks from the free list."""
        for _ in range(count):
            token = seq["tokens"]
            if token % p["block_lines"] == 0:
                seq["blocks"].append(free.pop())
                if structure:
                    b.acquire_range(seq["server"], seq["blocks"][-1], block_bytes)
            addr = token_line(seq, token)
            take_line(seq["server"], addr)
            b.write(seq["server"], addr + choose.randrange(line // size) * size, size)
            seq["tokens"] += 1

    def start():
        role = "cpu" if choose.randrange(100) < p["cpu_percent"] else "accel"
        length = choose.randint(p["min_tokens"], p["max_tokens"])
        seq = {"server": next_server(role), "role": role, "length": length, "tokens": 0,
               "blocks": []}
        append(seq, length // 2)
        return seq

    for a in range(weights, weights + p["weight_lines"] * line, size):
        b.write(cpus[0], a, size)
    for acc in accels:
        b.handoff(cpus[0], acc, weights, p["weight_lines"] * line)
    active = [start() for _ in range(p["sequences"])]
    weight_turn = 0

    for step in range(p["steps"]):
        if p["migrate_every"] and step and step % p["migrate_every"] == 0:
            seq = choose.choice(active)
            seq["role"] = "accel" if seq["role"] == "cpu" else "cpu"
            seq["server"] = next_server(seq["role"])
        scheduler = cpus[step % len(cpus)]
        if structure:
            b.acquire_range(scheduler, control, p["sequences"] * line)
        for slot in range(p["sequences"]):
            take_line(scheduler, control + slot * line)
            b.write(scheduler, control + slot * line + choose.randrange(line // size) * size, size)
        servers = sorted({seq["server"] for seq in active})
        if structure:
            for server in servers:
                b.acquire_range(server, control, p["sequences"] * line)

        for acc in accels:
            for i in range(p["weight_lines_per_step"]):
                b.read(acc, weights + (weight_turn + i) % p["weight_lines"] * line, size)
        weight_turn += p["weight_lines_per_step"]
        for slot, seq in enumerate(active):
            server = seq["server"]
            take_line(server, control + slot * line)
            b.read(server, control + slot * line, size)
            take_blocks(server, seq)
            for token in range(seq["tokens"]):
                take_line(server, token_line(seq, token))
                b.read(server, token_line(seq, token), size)
            append(seq, 1)
            out = outputs[server] + slot * line
            take_line(server, out)
            b.write(server, out, size)

        for server in servers:
            if structure:
                b.acquire_range(scheduler, outputs[server], p["sequences"] * line)
        for slot, seq in enumerate(active):
            out = outputs[seq["server"]] + slot * line
            take_line(scheduler, out)
            b.read(scheduler, out, size)
            if seq["tokens"] >= seq["length"]:
                free.extend(reversed(seq["blocks"]))
                active[slot] = start()
