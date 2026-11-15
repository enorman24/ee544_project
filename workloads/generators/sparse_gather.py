"""Synthetic sparse lookups into a large table (embedding or hash-table style).

The CPU writes the table and publishes it. Each step, the accelerator reads
`lookups_per_step` seeded-random elements (random line, random aligned
offset), writes an output buffer and publishes it; the CPU reads the output.
Every `update_every` steps, before that step's lookups, the CPU writes one
element of each of `updates` seeded-random table lines and hands each line to
the accelerator separately, so sharing lands on scattered single lines.

The table is several times the cache, so a region usually sees about one
touched line before its lines are evicted: low spatial locality. Lookups are
uniformly random, not skewed like real embedding traffic, and the output
values are random, not computed from the lookups.
"""

from dgtrace import ACCESS_SIZES, GenerationError, rng_stream

VERSION = 1
DESCRIPTION = ("Synthetic sparse lookups: the accelerator reads seeded-random table "
               "elements and writes an output buffer; the CPU occasionally updates "
               "scattered table lines and hands them over.")
PARAMS = ("table_bytes", "lookups_per_step", "steps", "update_every", "updates",
          "out_bytes", "access_bytes")
CHOICE_STREAM = 1  # random stream for lookups and updates, separate from write values

CPU, ACC = 0, 1


def generate(b, layout, p, seed):
    line, size = b.line_bytes, p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("lookups_per_step", "steps", "update_every"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    for key in ("table_bytes", "out_bytes"):
        if p[key] <= 0 or p[key] % line:
            raise GenerationError(f"{key} must be a positive multiple of line_bytes")
    table_lines = p["table_bytes"] // line
    if p["updates"] > table_lines:
        raise GenerationError("updates must not exceed the number of table lines")
    table = layout.alloc("table", p["table_bytes"])
    out = layout.alloc("out", p["out_bytes"])
    choose = rng_stream(seed, CHOICE_STREAM)

    def element(line_index):
        return table + line_index * line + choose.randrange(line // size) * size

    for a in range(table, table + p["table_bytes"], size):
        b.write(CPU, a, size)
    b.handoff(CPU, ACC, table, p["table_bytes"])

    for step in range(p["steps"]):
        if step % p["update_every"] == 0:
            for line_index in choose.sample(range(table_lines), p["updates"]):
                addr = element(line_index)
                b.write(CPU, addr, size)
                b.handoff(CPU, ACC, addr - addr % line, line)
        for _ in range(p["lookups_per_step"]):
            b.read(ACC, element(choose.randrange(table_lines)), size)
        for a in range(out, out + p["out_bytes"], size):
            b.write(ACC, a, size)
        b.handoff(ACC, CPU, out, p["out_bytes"])
        for a in range(out, out + p["out_bytes"], size):
            b.read(CPU, a, size)
