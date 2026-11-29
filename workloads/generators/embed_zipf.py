"""Synthetic skewed embedding (or RAG index) lookups with updates to hot rows.

A table holds `table_lines` one-line rows. Row popularity is Zipf with
exponent `zipf_exponent_percent` / 100 over a seeded rank order, so the hot
rows are scattered across the table (and across regions). The CPU writes the
table once and hands it to the accelerator. Each of `steps` steps, the CPU
updates `updates_per_step` rows drawn from the same skewed popularity (a
read-modify-write of one element, as online training or index ingest would),
so updates land on rows the accelerator keeps cached. The accelerator then
reads `gathers_per_step` whole rows drawn by popularity, writes `out_bytes`
of pooled output and hands it to the CPU, which reads it.

`structure_handoffs` sets the software handoffs. 0: the CPU hands each
updated row to the accelerator, the best a software that tracks every dirty
row can do. 1: after its updates the CPU hands the whole table over, as
software that does not track which rows changed must; the accelerator then
loses every cached row each step.

With more agents the CPUs write the table in slices and hand each to every
accelerator; CPU j mod (number of CPUs) makes update j, taking the row from
its previous writer first; the accelerators split each step's gathers (the
first ones take one extra when it does not divide) and each writes its slice
of the output; the CPU numbered step mod (number of CPUs) reads the output.

The table starts a seeded 0 to `buffer_align` / `line_bytes` - 1 lines past an
aligned boundary, and the output on the next `buffer_align` block at the offset
where the table ended, so the two cover the directory's sets evenly and share
no region.

Seeds pick the table's offset, the rank order (which rows are hot), every
gather and update, and the elements written. Values are random, not sums of the gathered rows.
"""

import bisect
import itertools

from dgtrace import ACCESS_SIZES, GenerationError, require_accelerators, rng_stream

VERSION = 2
DESCRIPTION = ("Synthetic skewed embedding lookups: the accelerator gathers Zipf-popular "
               "rows of a table and writes pooled output; the CPU updates rows drawn "
               "from the same popularity, so updates hit the accelerator's hot rows.")
PARAMS = ("table_lines", "zipf_exponent_percent", "gathers_per_step", "updates_per_step",
          "steps", "out_bytes", "structure_handoffs", "access_bytes")
CHOICE_STREAM = 1  # random stream for hot-row placement, gathers and updates


def generate(b, layout, p, seed):
    require_accelerators(b, "embed_zipf")
    line, size = b.line_bytes, p["access_bytes"]
    cpus, accels = b.cpus, b.accels
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("table_lines", "gathers_per_step", "steps"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["structure_handoffs"] not in (0, 1):
        raise GenerationError("structure_handoffs must be 0 or 1")
    if p["out_bytes"] <= 0 or p["out_bytes"] % line:
        raise GenerationError("out_bytes must be a positive multiple of line_bytes")
    table_bytes = p["table_lines"] * line
    choose = rng_stream(seed, CHOICE_STREAM)
    first_shift = choose.randrange(layout.align // line) * line
    table = layout.alloc("table", table_bytes, first_shift)
    out = layout.alloc("out", p["out_bytes"], layout.packed_shift(first_shift))
    row_of_rank = choose.sample(range(p["table_lines"]), p["table_lines"])
    exponent = p["zipf_exponent_percent"] / 100
    cumulative = list(itertools.accumulate(
        (rank + 1) ** -exponent for rank in range(p["table_lines"])))

    def popular_row():
        rank = bisect.bisect_right(cumulative, choose.random() * cumulative[-1])
        return table + row_of_rank[min(rank, p["table_lines"] - 1)] * line

    def each(start, length):
        return range(start, start + length, size)

    table_slices = b.partition(table, table_bytes, len(cpus))
    for cpu, (start, length) in zip(cpus, table_slices):
        for a in each(start, length):
            b.write(cpu, a, size)
    for cpu, (start, length) in zip(cpus, table_slices):
        for acc in accels:
            if length:
                b.handoff(cpu, acc, start, length)
    out_slices = b.partition(out, p["out_bytes"], len(accels))
    gathers_each, gathers_extra = divmod(p["gathers_per_step"], len(accels))

    for step in range(p["steps"]):
        updated = []
        for j in range(p["updates_per_step"]):
            cpu = cpus[j % len(cpus)]
            row = popular_row()
            if p["structure_handoffs"]:
                b.acquire_range(cpu, table, table_bytes)
            else:
                b.acquire(cpu, row)
            b.rmw(cpu, row + choose.randrange(line // size) * size, size)
            updated.append((cpu, row))
        if p["structure_handoffs"]:
            for cpu in sorted({cpu for cpu, _ in updated}):
                for acc in accels:
                    b.handoff(cpu, acc, table, table_bytes)
        else:
            for cpu, row in dict.fromkeys(updated):
                if b.last_writer_of(row) == cpu:  # a later update by another CPU hands it on
                    for acc in accels:
                        b.handoff(cpu, acc, row, line)
        reader = cpus[step % len(cpus)]
        for j, acc in enumerate(accels):
            for _ in range(gathers_each + (j < gathers_extra)):
                for a in each(popular_row(), line):
                    b.read(acc, a, size)
            start, length = out_slices[j]
            for a in each(start, length):
                b.write(acc, a, size)
            if length:
                b.handoff(acc, reader, start, length)
        for a in each(out, p["out_bytes"]):
            b.read(reader, a, size)
