"""Synthetic CPU-to-accelerator data passing (producer/consumer handoff).

Per iteration: the CPU writes an input buffer and publishes it; the
accelerator reads it, writes an output buffer and publishes that; the CPU
reads the output. `buffers: 2` alternates two buffer sets (double buffering).
In a globally serialized trace that changes reuse distance and cache
footprint, not overlap. Values are random, not computed from the input.
"""

from dgtrace import ACCESS_SIZES, GenerationError

VERSION = 2  # 2: independent PRNG streams, preset name no longer in the trace
DESCRIPTION = ("Synthetic CPU-to-accelerator data passing: CPU writes input, handoff, "
               "accelerator reads input and writes output, handoff, CPU reads output.")
PARAMS = ("in_bytes", "out_bytes", "iterations", "buffers", "access_bytes")

CPU, ACC = 0, 1


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    if p["access_bytes"] not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if p["buffers"] not in (1, 2):
        raise GenerationError("buffers must be 1 or 2")
    if p["iterations"] < 1:
        raise GenerationError("iterations must be at least 1")
    for key in ("in_bytes", "out_bytes"):
        if p[key] <= 0 or p[key] % b.line_bytes:
            raise GenerationError(f"{key} must be a positive multiple of line_bytes")
    size = p["access_bytes"]
    sets = [(layout.alloc(f"in{i}", p["in_bytes"]), layout.alloc(f"out{i}", p["out_bytes"]))
            for i in range(p["buffers"])]

    for it in range(p["iterations"]):
        inp, out = sets[it % p["buffers"]]
        for a in range(inp, inp + p["in_bytes"], size):
            b.write(CPU, a, size)
        b.handoff(CPU, ACC, inp, p["in_bytes"])
        for a in range(inp, inp + p["in_bytes"], size):
            b.read(ACC, a, size)
        for a in range(out, out + p["out_bytes"], size):
            b.write(ACC, a, size)
        b.handoff(ACC, CPU, out, p["out_bytes"])
        for a in range(out, out + p["out_bytes"], size):
            b.read(CPU, a, size)
