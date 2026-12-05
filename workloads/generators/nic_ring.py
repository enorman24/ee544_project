"""Synthetic NIC descriptor rings: the accelerator is a NIC and a CPU its driver.

Each queue has an RX ring and a TX ring of `descriptors` descriptors of
`descriptor_bytes` each, packed into lines (four 16-byte descriptors per
64-byte line, as in CC-NIC), and per ring a pool of `buffers`
packet buffers of `buffer_bytes`. Packet k of a ring uses descriptor k mod
`descriptors` and buffer k mod `buffers`. The CPU first posts every RX
descriptor. Then, batch by batch (`batch` packets per ring):

- RX: the NIC reads each descriptor, writes a `packet_bytes` packet into its
  buffer and writes the descriptor back (completion). It hands the packets and
  descriptor lines to the CPU, which reads each descriptor and packet and
  reposts the descriptor (writes it), then hands the descriptor lines back.
- TX, the mirror image: the CPU writes each packet and its descriptor and hands
  them to the NIC, which reads both and writes the descriptor back. The CPU then
  reads the completed descriptors to reclaim the buffers.

`inline_flag` picks how the two sides signal. 0: separate head and tail lines,
one line each per ring, in their own allocation. The CPU writes a ring's tail
after posting and the NIC reads it; the NIC writes the head after completing
and the CPU reads it. 1: CC-NIC's ready flag inside the descriptor, so there
are no head or tail lines and the descriptor reads are the polls. `tx` 0 runs
the RX ring only. With both rings each packet is written once and read once,
and about half the writes are the NIC's.

With more agents there is one queue (both rings, pools and control lines) for
every CPU and accelerator pair, as with multi-queue NICs that give each core
its own queue; the queues take turns batch by batch.

Simplifications: each side drains a batch before the other starts, so at most
`batch` descriptors and buffers are in flight and the pool can be smaller than
the ring (`batch` <= `buffers`, `batch` <= `descriptors`). A packet starts at
its buffer's first byte and is written and read whole, `packet_bytes` rounded
up to `access_bytes` (1500 B in 8-byte accesses touches 1504 B, 24 lines).
Descriptor, head and tail values are random, not buffer addresses or counts,
and the NIC writes back the whole descriptor. HANDOFFs cover exactly the lines
written: the packet's lines and each run of descriptor lines a batch wrote.
Addresses do not depend on the seed.
"""

from dgtrace import ACCESS_SIZES, GenerationError, indexed_name, require_accelerators

VERSION = 1
DESCRIPTION = ("Synthetic NIC rings: the NIC writes RX packets and descriptors for the CPU "
               "to read and repost, and reads TX packets and descriptors the CPU wrote.")
PARAMS = ("descriptors", "descriptor_bytes", "buffers", "buffer_bytes", "packet_bytes",
          "packets", "batch", "inline_flag", "tx", "access_bytes")


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "nic_ring")
    line, size = b.line_bytes, p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("inline_flag", "tx"):
        if p[key] not in (0, 1):
            raise GenerationError(f"{key} must be 0 or 1")
    for key in ("descriptors", "buffers", "packets", "batch", "packet_bytes"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    desc_bytes = p["descriptor_bytes"]
    if desc_bytes < size or desc_bytes % size or line % desc_bytes:
        raise GenerationError("descriptor_bytes must be a multiple of access_bytes "
                              "that divides line_bytes")
    if p["descriptors"] * desc_bytes % line:
        raise GenerationError("descriptors must fill whole lines")
    if p["buffer_bytes"] <= 0 or p["buffer_bytes"] % line:
        raise GenerationError("buffer_bytes must be a positive multiple of line_bytes")
    packet_bytes = -(-p["packet_bytes"] // size) * size
    if packet_bytes > p["buffer_bytes"]:
        raise GenerationError("packet_bytes must fit buffer_bytes")
    if p["batch"] > p["descriptors"] or p["batch"] > p["buffers"]:
        raise GenerationError("batch must not exceed descriptors or buffers")

    ring_bytes = p["descriptors"] * desc_bytes
    pool_bytes = p["buffers"] * p["buffer_bytes"]
    directions = ("rx", "tx") if p["tx"] else ("rx",)
    pairs = [(cpu, acc) for cpu in b.cpus for acc in b.accels]
    queues = []
    for number, (cpu, nic) in enumerate(pairs):
        def name(base):
            return indexed_name(base, number, len(pairs))
        control = None
        if not p["inline_flag"]:
            control = layout.alloc(name("control"), 2 * len(directions) * line, role="control")
        rings = {}
        for i, d in enumerate(directions):
            # Descriptors carry ready and status fields; the pools hold the packets.
            ring = layout.alloc(name(f"{d}_ring"), ring_bytes, role="control")
            pool = layout.alloc(name(f"{d}_pool"), pool_bytes, role="data")
            head = tail = None  # the NIC writes head, the CPU writes tail
            if control is not None:
                head, tail = control + 2 * i * line, control + (2 * i + 1) * line
            rings[d] = (ring, pool, head, tail)
        queues.append((cpu, nic, rings))

    def each(start, length):
        return range(start, start + length, size)

    def descriptor(ring, k):
        return ring + (k % p["descriptors"]) * desc_bytes

    def packet(pool, k):
        return pool + (k % p["buffers"]) * p["buffer_bytes"]

    def hand_descriptors(producer, consumer, ring, batch):
        # One HANDOFF per run of consecutive descriptor lines (a batch splits at the wrap).
        lines = sorted({descriptor(ring, k) // line * line for k in batch})
        start = lines[0]
        for prev, cur in zip(lines, lines[1:] + [None]):
            if cur != prev + line:
                b.handoff(producer, consumer, start, prev + line - start)
                start = cur

    # The CPU posts every RX descriptor before the NIC's first packet.
    for cpu, nic, rings in queues:
        ring, _, _, tail = rings["rx"]
        for a in each(ring, ring_bytes):
            b.write(cpu, a, size)
        b.handoff(cpu, nic, ring, ring_bytes)
        if tail is not None:
            b.write(cpu, tail, size)
            b.handoff(cpu, nic, tail, line)

    for first in range(0, p["packets"], p["batch"]):
        batch = range(first, min(first + p["batch"], p["packets"]))
        for cpu, nic, rings in queues:
            ring, pool, head, tail = rings["rx"]
            if tail is not None:
                b.read(nic, tail, size)
            for k in batch:
                for a in each(descriptor(ring, k), desc_bytes):
                    b.read(nic, a, size)
                for a in each(packet(pool, k), packet_bytes):
                    b.write(nic, a, size)
                for a in each(descriptor(ring, k), desc_bytes):
                    b.write(nic, a, size)
            for k in batch:
                b.handoff(nic, cpu, packet(pool, k), b.round_to_lines(packet_bytes))
            hand_descriptors(nic, cpu, ring, batch)
            if head is not None:
                b.write(nic, head, size)
                b.handoff(nic, cpu, head, line)
                b.read(cpu, head, size)
            for k in batch:
                for a in each(descriptor(ring, k), desc_bytes):
                    b.read(cpu, a, size)
                for a in each(packet(pool, k), packet_bytes):
                    b.read(cpu, a, size)
                for a in each(descriptor(ring, k), desc_bytes):
                    b.write(cpu, a, size)
            hand_descriptors(cpu, nic, ring, batch)
            if tail is not None:
                b.write(cpu, tail, size)
                b.handoff(cpu, nic, tail, line)

            if not p["tx"]:
                continue
            ring, pool, head, tail = rings["tx"]
            for k in batch:
                for a in each(packet(pool, k), packet_bytes):
                    b.write(cpu, a, size)
                for a in each(descriptor(ring, k), desc_bytes):
                    b.write(cpu, a, size)
            for k in batch:
                b.handoff(cpu, nic, packet(pool, k), b.round_to_lines(packet_bytes))
            hand_descriptors(cpu, nic, ring, batch)
            if tail is not None:
                b.write(cpu, tail, size)
                b.handoff(cpu, nic, tail, line)
                b.read(nic, tail, size)
            for k in batch:
                for a in each(descriptor(ring, k), desc_bytes):
                    b.read(nic, a, size)
                for a in each(packet(pool, k), packet_bytes):
                    b.read(nic, a, size)
                for a in each(descriptor(ring, k), desc_bytes):
                    b.write(nic, a, size)
            hand_descriptors(nic, cpu, ring, batch)
            if head is not None:
                b.write(nic, head, size)
                b.handoff(nic, cpu, head, line)
                b.read(cpu, head, size)
            for k in batch:
                for a in each(descriptor(ring, k), desc_bytes):
                    b.read(cpu, a, size)
