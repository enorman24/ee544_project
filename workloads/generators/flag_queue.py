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

Simplifications: the accelerator consumes a whole batch before the CPU sends
the next, so the ring never fills (`batch` <= `slots`). Head and tail hold
random values, not message counts, and the CPU reads tail but acts on nothing.
"""

from dgtrace import ACCESS_SIZES, GenerationError

VERSION = 1
DESCRIPTION = ("Synthetic ring-buffer queue: the CPU writes batches of slot data and a "
               "head line, the accelerator reads them and writes a tail line.")
PARAMS = ("slots", "slot_bytes", "messages", "batch", "separate_control", "access_bytes")

CPU, ACC = 0, 1


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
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
    if p["separate_control"]:
        head = layout.alloc("control", 2 * line)
        ring = layout.alloc("ring", ring_bytes)
    else:
        head = layout.alloc("control_and_ring", 2 * line + ring_bytes)
        ring = head + 2 * line
    tail = head + line

    def slot(message):
        return ring + (message % p["slots"]) * p["slot_bytes"]

    for first in range(0, p["messages"], p["batch"]):
        batch = range(first, min(first + p["batch"], p["messages"]))
        b.read(CPU, tail, size)
        for m in batch:
            for a in range(slot(m), slot(m) + p["slot_bytes"], size):
                b.write(CPU, a, size)
        b.write(CPU, head, size)
        for m in batch:
            b.handoff(CPU, ACC, slot(m), p["slot_bytes"])
        b.handoff(CPU, ACC, head, line)

        b.read(ACC, head, size)
        for m in batch:
            for a in range(slot(m), slot(m) + p["slot_bytes"], size):
                b.read(ACC, a, size)
        b.write(ACC, tail, size)
        b.handoff(ACC, CPU, tail, line)
