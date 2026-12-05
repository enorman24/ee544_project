"""Constrained-random accesses to a small pool of lines (verification stress test).

This pattern stresses the protocol, the model and the RTL; it does not imitate
an application and is not for comparing modes. Each of `ops` operations picks
a random agent (any of the configuration's agents, whatever its role), a random
line, an operation and an access size. `hot_lines` lines, chosen at random across the pool, receive `hot_percent`% of the
accesses; the rest go to the other lines. `write_percent`% of operations
write, split evenly between a plain write and a read-modify-write. The size
comes from ACCESS_SIZES at a random aligned offset in the line. Before an
agent touches a line another agent wrote last, the writer hands that line
over with a single-line HANDOFF, so data sharing is legal but unpredictable.

Seeds pick every choice, so one preset gives a different trace per seed.
"""

from dgtrace import ACCESS_SIZES, GenerationError, rng_stream

VERSION = 1
DESCRIPTION = ("Constrained-random stress test: random agent, line, operation and size "
               "over a pool with a hot subset, with single-line handoffs before sharing.")
PARAMS = ("lines", "hot_lines", "hot_percent", "write_percent", "ops")
CHOICE_STREAM = 1  # random stream for every choice, separate from write values


def generate(b, layout, p, seed):
    line = b.line_bytes
    if p["ops"] < 1:
        raise GenerationError("ops must be at least 1")
    if not 1 <= p["hot_lines"] < p["lines"]:
        raise GenerationError("hot_lines must be at least 1 and less than lines")
    for key in ("hot_percent", "write_percent"):
        if p[key] > 100:
            raise GenerationError(f"{key} must be at most 100")
    # Every agent rewrites the pool's lines one at a time (range policies do not run on it).
    pool = layout.alloc("pool", p["lines"] * line, role="control")
    choose = rng_stream(seed, CHOICE_STREAM)
    hot = choose.sample(range(p["lines"]), p["hot_lines"])
    cold = [i for i in range(p["lines"]) if i not in hot]

    for _ in range(p["ops"]):
        agent = choose.randrange(b.agent_count)
        index = choose.choice(hot if choose.randrange(100) < p["hot_percent"] else cold)
        is_write = choose.randrange(100) < p["write_percent"]
        is_rmw = is_write and choose.randrange(2) == 1
        size = choose.choice(ACCESS_SIZES)
        addr = pool + index * line + choose.randrange(line // size) * size
        writer = b.last_writer_of(addr)
        if writer is not None and writer != agent:
            b.handoff(writer, agent, pool + index * line, line)
        if is_rmw:
            b.rmw(agent, addr, size)
        elif is_write:
            b.write(agent, addr, size)
        else:
            b.read(agent, addr, size)
