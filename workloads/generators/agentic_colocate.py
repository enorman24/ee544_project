"""Synthetic agentic serving: CPU tool phases share the directory with accelerator decode.

The accelerator serves `requests` requests. Each step it reads the CPU's
`mask_lines` output mask (a structured-output grammar mask the CPU writes and
hands over every step), and for every request not waiting on a tool it reads
the request's `kv_lines` reused lines, writes one of them (the token
appended, in turn), and writes the token in the request's output line.

When no tool call is in flight, a seeded request calls a tool with
probability 1 / `tool_every` per step: the accelerator hands its output line
to the CPU, which reads it. The tool phase
lasts `tool_steps` steps, in which the CPU scans `scan_lines_per_step` lines
of its private `index_lines` index per step (a retrieval scan, read-only).
Then the CPU writes `result_lines` lines into the request's prompt buffer of
`prompt_lines` lines and hands them over; the accelerator reads them and the
request decodes again. Meanwhile the accelerator keeps decoding the other
requests: co-location. The scan needs no sharing, but in line mode every
line it caches takes a line entry, so with a small line table the scan
evicts entries of the accelerator's reused lines; a region entry covers the
scan's lines with fewer entries. MGD left this multiprogrammed case for
future work.

`structure_handoffs` sets the software handoffs. 0: exactly the lines
written (the output line, the result lines). 1: the whole output array and
the whole prompt buffer of the request. Software has no directory, so the
scan costs it nothing: this workload can favor software.

With more agents request r is served by accelerator r mod X; the tool call
numbered n runs on CPU n mod C, which scans its own index; CPU (step mod C)
writes each step's mask.

Each buffer starts on its own `buffer_align` block at the offset where the
previous one ended, the first a seeded 0 to `buffer_align` / `line_bytes` - 1
lines in, so the buffers cover the directory's sets evenly and no two share a
region.

`accel_stream_lines` above 0 adds a stream to every accelerator: that many
distinct lines of its own, each read once and never again, spread evenly over
the steps. A read-only stream keeps the cost to what the lines occupy: one
cache fill and one directory entry each, with no writeback, ownership change
or handoff to add to it, and nothing for software mode or a self-invalidating
cache to maintain. The stream fills each accelerator's cache and the directory
the way a bulk copy's source would, so it competes for entries with the lines
the CPUs and the accelerator reuse. 0 adds nothing: the trace is the one
without the knob. With it on, every other record is unchanged, in order, and
the stream's buffers come after all the others.

Seeds pick when tool calls happen and which request calls, the first buffer's
offset, the scan's starting line, the order of the requests' reused lines in
memory, and the elements written. The stream's addresses are in order and take
nothing from the seed.
"""

from dgtrace import (ACCESS_SIZES, GenerationError, indexed_name, require_accelerators,
                     rng_stream)

VERSION = 2
DESCRIPTION = ("Synthetic agentic serving: the accelerator decodes several requests over "
               "reused lines while a CPU runs retrieval-scan tool phases, with a per-step "
               "mask handoff and small per-tool-call handoffs.")
PARAMS = ("requests", "kv_lines", "steps", "mask_lines", "tool_every", "tool_steps",
          "index_lines", "scan_lines_per_step", "result_lines", "prompt_lines",
          "structure_handoffs", "access_bytes", "accel_stream_lines")
CHOICE_STREAM = 1  # random stream for placement and scan start, separate from write values


def generate(b, layout, p, seed):
    require_accelerators(b, "agentic_colocate")
    line, size = b.line_bytes, p["access_bytes"]
    cpus, accels = b.cpus, b.accels
    if size not in ACCESS_SIZES:
        raise GenerationError(f"access_bytes must be one of {ACCESS_SIZES}")
    for key in ("requests", "kv_lines", "steps", "mask_lines", "tool_every", "tool_steps",
                "index_lines", "result_lines"):
        if p[key] < 1:
            raise GenerationError(f"{key} must be at least 1")
    if p["structure_handoffs"] not in (0, 1):
        raise GenerationError("structure_handoffs must be 0 or 1")
    if p["result_lines"] > p["prompt_lines"]:
        raise GenerationError("result_lines must not exceed prompt_lines")
    if p["scan_lines_per_step"] > p["index_lines"]:
        raise GenerationError("scan_lines_per_step must not exceed index_lines")
    choose = rng_stream(seed, CHOICE_STREAM)
    requests = p["requests"]
    first_shift = choose.randrange(layout.align // line) * line
    # Each KV line is one accelerator's.
    kv = layout.alloc("kv", requests * p["kv_lines"] * line, first_shift, role="private")
    kv_line_of = choose.sample(range(requests * p["kv_lines"]), requests * p["kv_lines"])
    outputs = layout.alloc("outputs", requests * line, layout.packed_shift(first_shift), role="data")
    prompts = layout.alloc("prompts", requests * p["prompt_lines"] * line,
                           layout.packed_shift(first_shift), role="data")
    mask = layout.alloc("mask", p["mask_lines"] * line, layout.packed_shift(first_shift), role="control")
    indexes = [layout.alloc(f"index{cpu}" if len(cpus) > 1 else "index", p["index_lines"] * line,
                            layout.packed_shift(first_shift), role="private") for cpu in cpus]
    scan_at = [choose.randrange(p["index_lines"]) for _ in cpus]
    # Allocated last so that the knob leaves every other address where it was.
    stream_lines = p["accel_stream_lines"]
    streams = [layout.alloc(indexed_name("stream", i, len(accels)), stream_lines * line,
                            layout.packed_shift(first_shift), role="private")
               for i in range(len(accels))] if stream_lines else []
    server = [accels[r % len(accels)] for r in range(requests)]
    structure = p["structure_handoffs"]

    def kv_line(r, i):
        return kv + kv_line_of[r * p["kv_lines"] + i] * line

    def element(addr):
        return addr + choose.randrange(line // size) * size

    tool = None  # (request, cpu, step the tool phase ends) of the call in flight
    calls = 0
    for step in range(p["steps"]):
        writer = cpus[step % len(cpus)]
        if structure:
            b.acquire_range(writer, mask, p["mask_lines"] * line)
        for i in range(p["mask_lines"]):
            if not structure:
                b.acquire(writer, mask + i * line)
            b.write(writer, element(mask + i * line), size)
        for acc in sorted(set(server)):
            b.handoff(writer, acc, mask, p["mask_lines"] * line)
            for i in range(p["mask_lines"]):
                b.read(acc, mask + i * line, size)

        if tool is None and choose.randrange(p["tool_every"]) == 0:
            r, cpu = choose.randrange(requests), cpus[calls % len(cpus)]
            calls += 1
            tool = (r, cpu, step + p["tool_steps"])
            if structure:
                b.handoff(server[r], cpu, outputs, requests * line)
            else:
                b.handoff(server[r], cpu, outputs + r * line, line)
            b.read(cpu, outputs + r * line, size)
        for r in range(requests):
            if tool is not None and tool[0] == r:
                continue
            acc = server[r]
            for i in range(p["kv_lines"]):
                b.read(acc, kv_line(r, i), size)
            b.write(acc, element(kv_line(r, step % p["kv_lines"])), size)
            b.write(acc, element(outputs + r * line), size)
        for acc, stream in zip(accels, streams):
            for i in range(stream_lines * step // p["steps"], stream_lines * (step + 1) // p["steps"]):
                b.read(acc, stream + i * line, size)
        if tool is not None:
            r, cpu, end = tool
            index = indexes[cpus.index(cpu)]
            for _ in range(p["scan_lines_per_step"]):
                at = scan_at[cpus.index(cpu)]
                b.read(cpu, index + at * line, size)
                scan_at[cpus.index(cpu)] = (at + 1) % p["index_lines"]
            if step + 1 == end:
                prompt = prompts + r * p["prompt_lines"] * line
                if structure:
                    b.acquire_range(cpu, prompt, p["prompt_lines"] * line)
                for i in range(p["result_lines"]):
                    if not structure:
                        b.acquire(cpu, prompt + i * line)
                    b.write(cpu, element(prompt + i * line), size)
                b.handoff(cpu, server[r], prompt,
                          (p["prompt_lines"] if structure else p["result_lines"]) * line)
                for i in range(p["result_lines"]):
                    b.read(server[r], prompt + i * line, size)
                tool = None
