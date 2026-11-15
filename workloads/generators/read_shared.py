"""Synthetic read sharing: both agents repeatedly read the same data.

The CPU writes `data_bytes` once and hands it to the accelerator. Then for
`passes` passes both agents read the whole buffer, alternating in chunks of
`chunk_ops` reads. Every `update_every` passes (0 turns updates off), before
that pass's reads, the CPU rewrites one element of each of `updates`
seeded-random lines and hands each updated line to the accelerator.

Simplifications: the agents' reads never overlap in time, as in every v1
trace, and an update writes one element of a line, not the whole line.
"""

from dgtrace import ACCESS_SIZES, GenerationError, rng_stream

VERSION = 1
DESCRIPTION = ("Synthetic read sharing: the CPU writes a buffer once, then both agents "
               "read all of it for several passes, with occasional CPU line updates.")
PARAMS = ("data_bytes", "passes", "chunk_ops", "update_every", "updates", "access_bytes")
CHOICE_STREAM = 1  # random stream for updated lines, separate from write values

CPU, ACC = 0, 1
AGENTS = (CPU, ACC)


def generate(b, layout, p, seed):
    line, size = b.line_bytes, p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("passes", "chunk_ops"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["data_bytes"] <= 0 or p["data_bytes"] % line:
        raise GenerationError("data_bytes must be a positive multiple of line_bytes")
    data_lines = p["data_bytes"] // line
    if p["update_every"] > 0 and not 1 <= p["updates"] <= data_lines:
        raise GenerationError("updates must be between 1 and the number of data lines "
                              "when update_every is above 0")
    base = layout.alloc("data", p["data_bytes"])
    choose = rng_stream(seed, CHOICE_STREAM)

    for a in range(base, base + p["data_bytes"], size):
        b.write(CPU, a, size)
    b.handoff(CPU, ACC, base, p["data_bytes"])

    for number in range(p["passes"]):
        if p["update_every"] > 0 and number > 0 and number % p["update_every"] == 0:
            for line_index in choose.sample(range(data_lines), p["updates"]):
                addr = base + line_index * line + choose.randrange(line // size) * size
                b.write(CPU, addr, size)
                b.handoff(CPU, ACC, base + line_index * line, line)
        streams = {a: iter(range(base, base + p["data_bytes"], size)) for a in AGENTS}
        while streams:
            for agent in list(streams):
                for _ in range(p["chunk_ops"]):
                    addr = next(streams[agent], None)
                    if addr is None:
                        del streams[agent]
                        break
                    b.read(agent, addr, size)
