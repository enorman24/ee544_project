"""Synthetic shared task queue: workers claim tasks with a fetch-add on one head line.

A queue holds a head line (the claim counter), a tail line, one descriptor
line per slot, and a payload area of `max_payload_lines` lines per slot. Each
of `rounds` rounds, a producer CPU writes `slots` tasks: for each, a seeded
payload of 1 to `max_payload_lines` lines and the descriptor, then the tail.
Then every task is claimed by one worker, any agent including the producer:
the worker reads and writes the head (a fetch-add, serialized like every v1
trace), reads the descriptor and the payload, and writes a status word in
the descriptor. The producer reads every status before the next round reuses
the slots. Which worker claims a task is data-dependent (seeded), so the head
line, the descriptors and the payloads move between agents at line
granularity: sharing only hardware coherence follows cheaply.

`accel_claim_percent` of the claims go to an accelerator, the rest to a CPU;
within a role the claims go round-robin, so every agent claims once its role
has claimed as many tasks as it has agents. With C CPUs, CPU (round mod C)
produces each round.

`separate_control` is the layout knob. 0 puts head, tail, descriptors and
payloads in one allocation, so control lines share regions with data. 1 puts
head and tail in their own allocation, which shares no region with the rest.
The first allocation starts a seeded 0 to `buffer_align` / `line_bytes` - 1
lines past an aligned boundary; the second starts on the next `buffer_align`
block at the offset where the first ended, so together they cover the
directory's sets evenly.

`structure_handoffs` sets the software handoffs. 0: before an agent touches a
line another agent wrote last, that writer hands over that one line; this is
an idealized software that knows exactly which lines changed. 1: before a
claim, a production or the status check, the agent takes the whole queue
(head, tail and descriptors) from every agent with writes it has not seen,
and a worker takes the task's whole payload area, the way a lock-protected
software queue flushes and invalidates the structure. Real software could
not do a fetch-add in a non-coherent cache at all: it would put the counter
in uncached memory with atomics at the memory controller, or take a lock.
The queue handoff stands in for that lock; uncached atomics are not modeled.

Seeds pick payload sizes, which role claims each task, the queue's offset,
the order of the payload areas in memory, and the elements written.
Simplifications: tasks are claimed in order and one at a time; head, tail and
status hold random values.
"""

from dgtrace import ACCESS_SIZES, GenerationError, require_accelerators, rng_stream

VERSION = 2
DESCRIPTION = ("Synthetic shared task queue: a producer CPU writes tasks, any agent "
               "claims each with a fetch-add on a shared head line, reads the descriptor "
               "and payload and writes a status; seeded sizes and claimers.")
PARAMS = ("slots", "max_payload_lines", "rounds", "accel_claim_percent", "separate_control",
          "structure_handoffs", "access_bytes")
CHOICE_STREAM = 1  # random stream for sizes, claimers and placement, separate from write values


def generate(b, layout, p, seed):
    require_accelerators(b, "taskq_steal")
    line, size = b.line_bytes, p["access_bytes"]
    cpus, accels = b.cpus, b.accels
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("slots", "max_payload_lines", "rounds"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    for key in ("separate_control", "structure_handoffs"):
        if p[key] not in (0, 1):
            raise GenerationError(f"{key} must be 0 or 1")
    if p["accel_claim_percent"] > 100:
        raise GenerationError("accel_claim_percent must be at most 100")
    slots, area = p["slots"], p["max_payload_lines"] * line
    choose = rng_stream(seed, CHOICE_STREAM)
    first_shift = choose.randrange(layout.align // line) * line
    if p["separate_control"]:
        head = layout.alloc("control", 2 * line, first_shift, role="control")
        # Descriptors carry ready and status fields, which make the allocation control.
        descriptors = layout.alloc("descriptors_and_payloads", slots * line + slots * area,
                                   layout.packed_shift(first_shift), role="control")
    else:
        head = layout.alloc("queue", 2 * line + slots * line + slots * area, first_shift, role="control")
        descriptors = head + 2 * line
    tail = head + line
    payload_pool = descriptors + slots * line
    payload = [payload_pool + i * area for i in choose.sample(range(slots), slots)]
    control_ranges = ([(head, 2 * line), (descriptors, slots * line)] if p["separate_control"]
                      else [(head, 2 * line + slots * line)])

    def take(agent, addr):
        if not p["structure_handoffs"]:
            b.acquire(agent, addr)

    def take_queue(agent):
        if p["structure_handoffs"]:
            for start, length in control_ranges:
                b.acquire_range(agent, start, length)

    def element(addr):
        return addr + choose.randrange(line // size) * size

    claims = {"cpu": 0, "accel": 0}

    def claimer():
        role = "accel" if choose.randrange(100) < p["accel_claim_percent"] else "cpu"
        group = accels if role == "accel" else cpus
        claims[role] += 1
        return group[(claims[role] - 1) % len(group)]

    for number in range(p["rounds"]):
        producer = cpus[number % len(cpus)]
        sizes = [1 + choose.randrange(p["max_payload_lines"]) for _ in range(slots)]
        take_queue(producer)
        for slot in range(slots):
            if p["structure_handoffs"]:
                b.acquire_range(producer, payload[slot], area)
            for a in range(payload[slot], payload[slot] + sizes[slot] * line, size):
                take(producer, a)
                b.write(producer, a, size)
            take(producer, descriptors + slot * line)
            b.write(producer, element(descriptors + slot * line), size)
        take(producer, tail)
        b.write(producer, tail, size)

        for slot in range(slots):
            worker = claimer()
            take_queue(worker)
            take(worker, head)
            b.rmw(worker, head, size)
            take(worker, descriptors + slot * line)
            b.read(worker, descriptors + slot * line, size)
            if p["structure_handoffs"]:
                b.acquire_range(worker, payload[slot], area)
            for a in range(payload[slot], payload[slot] + sizes[slot] * line, size):
                take(worker, a)
                b.read(worker, a, size)
            b.write(worker, element(descriptors + slot * line), size)

        take_queue(producer)
        for slot in range(slots):
            take(producer, descriptors + slot * line)
            b.read(producer, descriptors + slot * line, size)
