"""Synthetic bulk private data with a small shared subset.

Each agent streams read-modify-writes over its own private array. After every
`shared_every` private accesses it does a read-modify-write on a seeded-random
line of a small shared buffer. When the other agent wrote that line last, a
single-line HANDOFF from that agent comes first, standing in for a lock
release/acquire. The agents alternate in chunks of `chunk_ops` operations.

`interleave_lines` is the granularity knob. 0 puts each private array in its
own aligned buffer. k > 0 alternates k-line blocks of the two agents' private
data in one buffer, so a region of more than k lines holds both agents' lines
(same region, different lines) even though no line is ever shared.
"""

from dgtrace import ACCESS_SIZES, GenerationError, rng_stream

VERSION = 3  # 3: Python's random instead of an in-repo splitmix64
DESCRIPTION = ("Synthetic bulk private data with a small shared subset: per-agent "
               "streaming read-modify-writes plus occasional lock-style shared updates.")
PARAMS = ("private_bytes", "interleave_lines", "shared_lines", "shared_every",
          "chunk_ops", "passes", "access_bytes")
SHARED_STREAM = 1  # random stream for shared-line choice, separate from write values

AGENTS = (0, 1)


def generate(b, layout, p, seed):
    line, size, k = b.line_bytes, p["access_bytes"], p["interleave_lines"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("shared_lines", "shared_every", "chunk_ops", "passes"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if k < 0:
        raise GenerationError("interleave_lines must be at least 0")
    block = line * max(k, 1)
    if p["private_bytes"] <= 0 or p["private_bytes"] % block:
        raise GenerationError("private_bytes must be a positive multiple of "
                              "line_bytes * max(interleave_lines, 1)")

    if k == 0:
        bases = [layout.alloc(f"private{a}", p["private_bytes"]) for a in AGENTS]

        def private_addr(agent, offset):
            return bases[agent] + offset
    else:
        base = layout.alloc("private_interleaved", 2 * p["private_bytes"])

        def private_addr(agent, offset):
            local_line, within = divmod(offset, line)
            blk, off = divmod(local_line, k)
            return base + ((2 * blk + agent) * k + off) * line + within
    shared = layout.alloc("shared", p["shared_lines"] * line)
    choose = rng_stream(seed, SHARED_STREAM)

    def stream(agent):
        count = 0
        for _ in range(p["passes"]):
            for offset in range(0, p["private_bytes"], size):
                yield private_addr(agent, offset)
                count += 1
                if count % p["shared_every"] == 0:
                    yield None  # shared access; the line is chosen when it runs

    streams = {a: stream(a) for a in AGENTS}
    while streams:
        for agent in list(streams):
            for _ in range(p["chunk_ops"]):
                addr = next(streams[agent], StopIteration)
                if addr is StopIteration:
                    del streams[agent]
                    break
                if addr is None:
                    addr = shared + choose.randrange(p["shared_lines"]) * line
                    writer = b.last_writer_of(addr)
                    if writer is not None and writer != agent:
                        b.handoff(writer, agent, addr, line)
                b.rmw(agent, addr, size)
