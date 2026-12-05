"""Synthetic CPU-to-accelerator data passing (producer/consumer handoff).

Per iteration: the CPU writes an input buffer and publishes it; the
accelerator reads it, writes an output buffer and publishes that; the CPU
reads the output. `buffers: 2` alternates two buffer sets (double buffering).
In a globally serialized trace that changes reuse distance and cache
footprint, not overlap. Values are random, not computed from the input.

With more agents the work is data-parallel. Each CPU writes its slice of the
input (`in_bytes` split into nearly equal runs of lines) and hands it to every
accelerator. Each accelerator reads the whole input, writes its own output
buffer (`out_bytes`) and hands it to every CPU. Each CPU reads every output.
One CPU and one accelerator is the two-agent pattern.

`reuse_passes` (0: off) re-hands the unchanged input after an accelerator's
first read of it that many times: each CPU hands its slice to that accelerator
again without rewriting it, and the accelerator reads the whole input again.
This is Spandex's ReuseS case: a cache that drops its copies at every HANDOFF
(`accel_coherence: self_invalidate`) misses on each re-read of data that did
not change, while a tracked cache keeps them.
"""

from dgtrace import ACCESS_SIZES, GenerationError, require_accelerators

VERSION = 3  # 3: Python's random instead of an in-repo splitmix64
DESCRIPTION = ("Synthetic CPU-to-accelerator data passing: CPU writes input, handoff, "
               "accelerator reads input and writes output, handoff, CPU reads output.")
PARAMS = ("in_bytes", "out_bytes", "iterations", "buffers", "access_bytes", "reuse_passes")


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "handoff")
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
    cpus, accels = b.cpus, b.accels
    sets = []
    for i in range(p["buffers"]):
        inp = layout.alloc(f"in{i}", p["in_bytes"], role="data")
        outs = [layout.alloc(f"out{i}" if len(accels) == 1 else f"out{i}_acc{j}", p["out_bytes"], role="data")
                for j in range(len(accels))]
        sets.append((inp, outs))

    def each(start, length):
        return range(start, start + length, size)

    for it in range(p["iterations"]):
        inp, outs = sets[it % p["buffers"]]
        in_slices = b.partition(inp, p["in_bytes"], len(cpus))
        for cpu, (start, length) in zip(cpus, in_slices):
            for a in each(start, length):
                b.write(cpu, a, size)
        for cpu, (start, length) in zip(cpus, in_slices):
            for acc in accels:
                if length:
                    b.handoff(cpu, acc, start, length)
        for acc, out in zip(accels, outs):
            for a in each(inp, p["in_bytes"]):
                b.read(acc, a, size)
            for _ in range(p["reuse_passes"]):
                for cpu, (start, length) in zip(cpus, in_slices):
                    if length:
                        b.handoff(cpu, acc, start, length)
                for a in each(inp, p["in_bytes"]):
                    b.read(acc, a, size)
            for a in each(out, p["out_bytes"]):
                b.write(acc, a, size)
            for cpu in cpus:
                b.handoff(acc, cpu, out, p["out_bytes"])
        for cpu in cpus:
            for out in outs:
                for a in each(out, p["out_bytes"]):
                    b.read(cpu, a, size)
