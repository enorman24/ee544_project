"""Synthetic copy offload: the accelerator is a copy engine (DSA-like) and a CPU its client.

Each queue has `batch` descriptor lines and `batch` completion lines, and pools of
`buffers` source and `buffers` destination buffers of `copy_bytes` each. Copy k
uses descriptor and completion slot k mod `batch` and buffer pair k mod `buffers`.
Batch by batch (`batch` copies):

- The CPU writes each copy's source and its 64-byte descriptor, then hands the
  sources and the descriptor lines to the accelerator, with the completion lines
  whose status it zeroed after the previous batch.
- The accelerator reads each descriptor and source, writes the destination and
  a 32-byte completion record, and hands the completion lines back to the CPU,
  with the destinations when `read_result` is 1.
- The CPU reads each record's status, reads the destination when `read_result`
  is 1, and sets the status to zero for the slot's next use.

Per copy, the completion line changes hands twice (after the first batch), the
descriptor line and the source once, and the destination once when the CPU
reads it. With `read_result` 0 nobody
else touches a destination, so it is not handed over and stays with the
accelerator until its buffer comes round again.

With more agents there is one queue (descriptor and completion lines, pools) for
every CPU and accelerator pair, as with a work queue per client; the queues take
turns batch by batch.

Simplifications: each side finishes a batch before the other starts, so the CPU
polls each status once, after the copy. A batch's descriptors are submitted as
an array, without DSA's batch descriptor (an MMIO write, not memory) or its
batch completion record. Each descriptor and completion record starts its own
line; the CPU writes the whole descriptor and the engine the whole record.
Descriptor and record values are random, not addresses or status codes, except
the zero the CPU writes to the status. Addresses do not depend on the seed.
"""

from dgtrace import ACCESS_SIZES, GenerationError, indexed_name, require_accelerators

VERSION = 1
DESCRIPTION = ("Synthetic copy offload: the CPU writes sources and descriptors, the copy "
               "engine copies each source to a destination and writes a completion record, "
               "and the CPU polls the record and optionally reads the destination.")
PARAMS = ("copy_bytes", "buffers", "copies", "batch", "read_result", "access_bytes")

DESCRIPTOR_BYTES = 64
COMPLETION_BYTES = 32


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "copy_offload")
    line, size = b.line_bytes, p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if line < DESCRIPTOR_BYTES:
        raise GenerationError(f"line_bytes must be at least {DESCRIPTOR_BYTES}, one descriptor")
    if p["read_result"] not in (0, 1):
        raise GenerationError("read_result must be 0 or 1")
    for key in ("buffers", "copies", "batch"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["copy_bytes"] <= 0 or p["copy_bytes"] % line:
        raise GenerationError("copy_bytes must be a positive multiple of line_bytes")
    if p["batch"] > p["buffers"]:
        raise GenerationError("batch must not exceed buffers")

    g = p["copy_bytes"]
    pairs = [(cpu, acc) for cpu in b.cpus for acc in b.accels]
    queues = []
    for number, (cpu, engine) in enumerate(pairs):
        def name(base):
            return indexed_name(base, number, len(pairs))
        # Descriptors and completion records carry the ready and status fields.
        descriptors = layout.alloc(name("descriptors"), p["batch"] * line, role="control")
        completions = layout.alloc(name("completions"), p["batch"] * line, role="control")
        sources = layout.alloc(name("sources"), p["buffers"] * g, role="data")
        destinations = layout.alloc(name("destinations"), p["buffers"] * g, role="data")
        queues.append((cpu, engine, descriptors, completions, sources, destinations))

    def each(start, length):
        return range(start, start + length, size)

    for first in range(0, p["copies"], p["batch"]):
        batch = range(first, min(first + p["batch"], p["copies"]))
        slots = len(batch) * line  # a batch uses slots 0 .. len(batch) - 1
        for cpu, engine, descriptors, completions, sources, destinations in queues:
            def slot(base, k):
                return base + (k % p["batch"]) * line

            def buffer(pool, k):
                return pool + (k % p["buffers"]) * g

            for k in batch:
                for a in each(buffer(sources, k), g):
                    b.write(cpu, a, size)
                for a in each(slot(descriptors, k), DESCRIPTOR_BYTES):
                    b.write(cpu, a, size)
            for k in batch:
                b.handoff(cpu, engine, buffer(sources, k), g)
            b.handoff(cpu, engine, descriptors, slots)
            if first:  # the CPU zeroed these statuses after the previous batch
                b.handoff(cpu, engine, completions, slots)

            for k in batch:
                for a in each(slot(descriptors, k), DESCRIPTOR_BYTES):
                    b.read(engine, a, size)
                for a in each(buffer(sources, k), g):
                    b.read(engine, a, size)
                for a in each(buffer(destinations, k), g):
                    b.write(engine, a, size)
                for a in each(slot(completions, k), COMPLETION_BYTES):
                    b.write(engine, a, size)
            b.handoff(engine, cpu, completions, slots)
            if p["read_result"]:
                for k in batch:
                    b.handoff(engine, cpu, buffer(destinations, k), g)

            for k in batch:
                status = slot(completions, k)
                b.read(cpu, status, size)
                if p["read_result"]:
                    for a in each(buffer(destinations, k), g):
                        b.read(cpu, a, size)
                b.write(cpu, status, size, value=0)
