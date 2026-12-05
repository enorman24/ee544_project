"""Synthetic LLM decode memory pattern: weight streaming plus KV-cache append.

The CPU writes the weights and publishes them, and the accelerator writes the
KV cache for `prompt_tokens` (prefill, without weight reads). Each decode step
t: the CPU writes `io_in` (token input) and publishes it; the accelerator reads
it, streams all the weights, reads KV entries 0..pos-1, appends entry pos,
writes `io_out` and publishes it; the CPU reads `io_out`. There are no layers
or attention math, and the KV cache stays private to the accelerator.

With more agents the accelerators shard the model, like tensor parallelism.
Each accelerator streams its own slice of the weights, keeps its own slice of
every KV entry in a private region, and writes its slice of `io_out`; each
slice is a nearly equal run of lines. The CPUs write the weights in slices and
hand each accelerator the parts it streams. Decode step t is handled by CPU
t mod (number of CPUs), like a request thread: it writes `io_in`, which the
CPU of the previous step handed over, and reads all of `io_out`.
"""

from dgtrace import ACCESS_SIZES, GenerationError, indexed_name, require_accelerators

VERSION = 2  # 2: Python's random instead of an in-repo splitmix64
DESCRIPTION = ("Synthetic LLM decode memory pattern: per step the accelerator streams "
               "all weights, reads the KV cache and appends one entry, with a small "
               "CPU input/output handoff. No layers or attention math.")
PARAMS = ("weight_bytes", "kv_bytes_per_token", "prompt_tokens", "decode_steps",
          "io_bytes", "access_bytes")


def overlap(first, second):
    """The (start, length) both (start, length) slices cover, or None."""
    low = max(first[0], second[0])
    high = min(first[0] + first[1], second[0] + second[1])
    return (low, high - low) if high > low else None


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    require_accelerators(b, "llm_decode")
    size = p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if p["decode_steps"] < 1:
        raise GenerationError("decode_steps must be at least 1")
    for key in ("weight_bytes", "kv_bytes_per_token", "io_bytes"):
        if p[key] <= 0 or p[key] % b.line_bytes:
            raise GenerationError(f"{key} must be a positive multiple of line_bytes")
    cpus, accels = b.cpus, b.accels
    tokens = p["prompt_tokens"] + p["decode_steps"]
    weights = layout.alloc("weights", p["weight_bytes"], role="data")
    kv_slice_bytes = [length for _, length in b.partition(0, p["kv_bytes_per_token"], len(accels))]
    kv = [layout.alloc(indexed_name("kv_cache", j, len(accels)), tokens * length, role="private") if length else None
          for j, length in enumerate(kv_slice_bytes)]
    io_in = layout.alloc("io_in", p["io_bytes"], role="data")
    io_out = layout.alloc("io_out", p["io_bytes"], role="data")
    weights_written = b.partition(weights, p["weight_bytes"], len(cpus))
    weights_streamed = b.partition(weights, p["weight_bytes"], len(accels))
    io_out_written = b.partition(io_out, p["io_bytes"], len(accels))

    def each(start, length):
        return range(start, start + length, size)

    for cpu, (start, length) in zip(cpus, weights_written):
        for a in each(start, length):
            b.write(cpu, a, size)
    for cpu, written in zip(cpus, weights_written):
        for acc, streamed in zip(accels, weights_streamed):
            shared = overlap(written, streamed)
            if shared:
                b.handoff(cpu, acc, *shared)
    for acc, base, length in zip(accels, kv, kv_slice_bytes):
        if base is not None:
            for a in each(base, p["prompt_tokens"] * length):
                b.write(acc, a, size)

    for t in range(p["decode_steps"]):
        pos = p["prompt_tokens"] + t
        cpu = cpus[t % len(cpus)]
        previous = cpus[(t - 1) % len(cpus)]
        if t > 0 and previous != cpu:
            b.handoff(previous, cpu, io_in, p["io_bytes"])
        for a in each(io_in, p["io_bytes"]):
            b.write(cpu, a, size)
        for acc in accels:
            b.handoff(cpu, acc, io_in, p["io_bytes"])
        for acc, streamed, base, length, (out_start, out_length) in zip(
                accels, weights_streamed, kv, kv_slice_bytes, io_out_written):
            for a in each(io_in, p["io_bytes"]):
                b.read(acc, a, size)
            for a in each(*streamed):
                b.read(acc, a, size)
            if base is not None:
                for a in each(base, pos * length):
                    b.read(acc, a, size)
                for a in each(base + pos * length, length):
                    b.write(acc, a, size)
            for a in each(out_start, out_length):
                b.write(acc, a, size)
            if out_length:
                b.handoff(acc, cpu, out_start, out_length)
        for a in each(io_out, p["io_bytes"]):
            b.read(cpu, a, size)
