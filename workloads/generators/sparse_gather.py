"""Synthetic sparse lookups into a large table (embedding or hash-table style).

The CPU writes the table and publishes it. Each step, the accelerator reads
`lookups_per_step` seeded-random elements (random line, random aligned
offset), writes an output buffer and publishes it; the CPU reads the output.
Every `update_every` steps, before that step's lookups, the CPU writes one
element of each of `updates` seeded-random table lines and hands each line to
the accelerator separately, so sharing lands on scattered single lines.

With more agents the CPUs write the table in slices (nearly equal runs of
lines) and hand each slice to every accelerator. The accelerators split each
step's `lookups_per_step` lookups (the first ones take one extra when it does
not divide) and each writes its slice of the output. CPU j mod (number of CPUs)
writes update j, and the CPU numbered step mod (number of CPUs) reads the
output.

The table is several times the cache, so a region usually sees about one
touched line before its lines are evicted: low spatial locality. Lookups are
uniformly random, not skewed like real embedding traffic, and the output
values are random, not computed from the lookups.
"""

from dgtrace import ACCESS_SIZES, GenerationError, require_accelerators, rng_stream

VERSION = 1
DESCRIPTION = ("Synthetic sparse lookups: the accelerator reads seeded-random table "
               "elements and writes an output buffer; the CPU occasionally updates "
               "scattered table lines and hands them over.")
PARAMS = ("table_bytes", "lookups_per_step", "steps", "update_every", "updates",
          "out_bytes", "access_bytes")
CHOICE_STREAM = 1  # random stream for lookups and updates, separate from write values


def generate(b, layout, p, seed):
    require_accelerators(b, "sparse_gather")
    line, size = b.line_bytes, p["access_bytes"]
    cpus, accels = b.cpus, b.accels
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
    table = layout.alloc("table", p["table_bytes"], role="data")
    out = layout.alloc("out", p["out_bytes"], role="data")
    choose = rng_stream(seed, CHOICE_STREAM)

    def element(line_index):
        return table + line_index * line + choose.randrange(line // size) * size

    table_slices = b.partition(table, p["table_bytes"], len(cpus))
    for cpu, (start, length) in zip(cpus, table_slices):
        for a in range(start, start + length, size):
            b.write(cpu, a, size)
    for cpu, (start, length) in zip(cpus, table_slices):
        for acc in accels:
            if length:
                b.handoff(cpu, acc, start, length)
    out_slices = b.partition(out, p["out_bytes"], len(accels))
    lookups_each, lookups_extra = divmod(p["lookups_per_step"], len(accels))

    for step in range(p["steps"]):
        if step % p["update_every"] == 0:
            for j, line_index in enumerate(choose.sample(range(table_lines), p["updates"])):
                cpu = cpus[j % len(cpus)]
                addr = element(line_index)
                b.acquire(cpu, addr)
                b.write(cpu, addr, size)
                for acc in accels:
                    b.handoff(cpu, acc, addr - addr % line, line)
        reader = cpus[step % len(cpus)]
        for j, acc in enumerate(accels):
            for _ in range(lookups_each + (j < lookups_extra)):
                b.read(acc, element(choose.randrange(table_lines)), size)
            start, length = out_slices[j]
            for a in range(start, start + length, size):
                b.write(acc, a, size)
            if length:
                b.handoff(acc, reader, start, length)
        for a in range(out, out + p["out_bytes"], size):
            b.read(reader, a, size)
