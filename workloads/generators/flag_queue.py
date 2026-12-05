"""Synthetic CPU-to-accelerator ring buffer with head and tail lines (doorbell queue).

The CPU sends `messages` messages in batches of `batch`. Per batch the CPU
reads the tail line, writes each message into its slot (slot = message number
mod `slots`), writes the head line and hands the written slot lines and the
head line to the accelerator. The accelerator reads head, reads those slots,
writes the tail line and hands it to the CPU. This is fine-grained true
sharing on the two control lines.

`separate_control` is the granularity knob. 0 puts the head line, the tail
line and the ring in one allocation, so control and data lines share regions.
1 puts head and tail in their own aligned allocation, away from the ring.

With more agents there is one queue for every CPU and accelerator pair: the
CPU is the producer and the accelerator the consumer, and each queue has its own
head, tail and ring (all with the same parameters; `messages` counts per
queue). The queues take their turns batch by batch, so one accelerator serves
several CPUs' queues in turn. Placement follows `separate_control` queue by
queue.

Simplifications: the accelerator consumes a whole batch before the CPU sends
the next, so the ring never fills (`batch` <= `slots`). Head and tail hold
random values, not message counts, and the CPU reads tail but acts on nothing.
"""

from dgtrace import ACCESS_SIZES, GenerationError, indexed_name, require_accelerators

VERSION = 1
DESCRIPTION = ("Synthetic ring-buffer queue: the CPU writes batches of slot data and a "
               "head line, the accelerator reads them and writes a tail line.")
PARAMS = ("slots", "slot_bytes", "messages", "batch", "separate_control", "access_bytes")


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "flag_queue")
    line, size = b.line_bytes, p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if p["separate_control"] not in (0, 1):
        raise GenerationError("separate_control must be 0 or 1")
    for key in ("slots", "messages", "batch"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["batch"] > p["slots"]:
        raise GenerationError("batch must not exceed slots")
    if p["slot_bytes"] <= 0 or p["slot_bytes"] % line:
        raise GenerationError("slot_bytes must be a positive multiple of line_bytes")
    ring_bytes = p["slots"] * p["slot_bytes"]
    pairs = [(cpu, acc) for cpu in b.cpus for acc in b.accels]
    queues = []  # (producer, consumer, head, tail, ring) per pair
    for number, (cpu, acc) in enumerate(pairs):
        if p["separate_control"]:
            head = layout.alloc(indexed_name("control", number, len(pairs)), 2 * line, role="control")
            ring = layout.alloc(indexed_name("ring", number, len(pairs)), ring_bytes, role="data")
        else:
            # The head and tail lines make the whole allocation control.
            head = layout.alloc(indexed_name("control_and_ring", number, len(pairs)),
                                2 * line + ring_bytes, role="control")
            ring = head + 2 * line
        queues.append((cpu, acc, head, head + line, ring))

    def slot(ring, message):
        return ring + (message % p["slots"]) * p["slot_bytes"]

    for first in range(0, p["messages"], p["batch"]):
        batch = range(first, min(first + p["batch"], p["messages"]))
        for cpu, acc, head, tail, ring in queues:
            b.read(cpu, tail, size)
            for m in batch:
                for a in range(slot(ring, m), slot(ring, m) + p["slot_bytes"], size):
                    b.write(cpu, a, size)
            b.write(cpu, head, size)
            for m in batch:
                b.handoff(cpu, acc, slot(ring, m), p["slot_bytes"])
            b.handoff(cpu, acc, head, line)

            b.read(acc, head, size)
            for m in batch:
                for a in range(slot(ring, m), slot(ring, m) + p["slot_bytes"], size):
                    b.read(acc, a, size)
            b.write(acc, tail, size)
            b.handoff(acc, cpu, tail, line)
