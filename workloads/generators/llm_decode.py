"""Synthetic LLM decode memory pattern: weight streaming plus KV-cache append.

The CPU writes the weights and publishes them, and the accelerator writes the
KV cache for `prompt_tokens` (prefill, without weight reads). Each decode step
t: the CPU writes `io_in` (token input) and publishes it; the accelerator reads
it, streams all the weights, reads KV entries 0..pos-1, appends entry pos,
writes `io_out` and publishes it; the CPU reads `io_out`. There are no layers
or attention math, and the KV cache stays private to the accelerator.
"""

from dgtrace import ACCESS_SIZES, GenerationError

VERSION = 2  # 2: Python's random instead of an in-repo splitmix64
DESCRIPTION = ("Synthetic LLM decode memory pattern: per step the accelerator streams "
               "all weights, reads the KV cache and appends one entry, with a small "
               "CPU input/output handoff. No layers or attention math.")
PARAMS = ("weight_bytes", "kv_bytes_per_token", "prompt_tokens", "decode_steps",
          "io_bytes", "access_bytes")

CPU, ACC = 0, 1


def generate(b, layout, p, seed):
    del seed  # only write values (drawn by the builder) depend on the seed
    size = p["access_bytes"]
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    if p["decode_steps"] < 1:
        raise GenerationError("decode_steps must be at least 1")
    for key in ("weight_bytes", "kv_bytes_per_token", "io_bytes"):
        if p[key] <= 0 or p[key] % b.line_bytes:
            raise GenerationError(f"{key} must be a positive multiple of line_bytes")
    tokens = p["prompt_tokens"] + p["decode_steps"]
    kv_entry = p["kv_bytes_per_token"]
    weights = layout.alloc("weights", p["weight_bytes"])
    kv = layout.alloc("kv_cache", tokens * kv_entry)
    io_in = layout.alloc("io_in", p["io_bytes"])
    io_out = layout.alloc("io_out", p["io_bytes"])

    def each(start, length):
        return range(start, start + length, size)

    for a in each(weights, p["weight_bytes"]):
        b.write(CPU, a, size)
    b.handoff(CPU, ACC, weights, p["weight_bytes"])
    for a in each(kv, p["prompt_tokens"] * kv_entry):
        b.write(ACC, a, size)

    for t in range(p["decode_steps"]):
        pos = p["prompt_tokens"] + t
        for a in each(io_in, p["io_bytes"]):
            b.write(CPU, a, size)
        b.handoff(CPU, ACC, io_in, p["io_bytes"])
        for a in each(io_in, p["io_bytes"]):
            b.read(ACC, a, size)
        for a in each(weights, p["weight_bytes"]):
            b.read(ACC, a, size)
        for a in each(kv, pos * kv_entry):
            b.read(ACC, a, size)
        for a in each(kv + pos * kv_entry, kv_entry):
            b.write(ACC, a, size)
        for a in each(io_out, p["io_bytes"]):
            b.write(ACC, a, size)
        b.handoff(ACC, CPU, io_out, p["io_bytes"])
        for a in each(io_out, p["io_bytes"]):
            b.read(CPU, a, size)
