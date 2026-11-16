# Real-program traces

Status: accepted (Elliot, 2026-11-15) and implemented in `real_trace.py`: the
rules below (markers, buffer table, placement, HANDOFFs, windows) and the
`synthetic: false` manifest in
[metrics](../../docs/metrics.md#model-result-format-v1). The
[SCALE-Sim accelerator phases](#accelerator-phases-from-scale-sim) are accepted
and implemented too. `make compare` does
not take real traces yet (it assumes synthetic ones); that comes with R4.

These traces come from running a real C program under Valgrind's Lackey tool,
which logs the address and size of every load and store. The program marks which
agent runs each phase: CPU phases are CPU code, and the accelerator phase is a
kernel function that the CPU runs, relabeled as agent 1. The addresses, sizes
and order of the accesses are the program's; the accelerator's access stream is
a CPU loop's, not an accelerator's dataflow. With `--scalesim` the accelerator
phases are instead the DRAM traffic that SCALE-Sim, a systolic-array simulator,
models for the same GEMM. Write values are seeded random values, because
neither tool records data.

| File | Role |
| --- | --- |
| `real_trace.py` | Compiles a program, runs it under Lackey with the log on a pipe, converts the log as it streams, and writes `trace` and `manifest.json` |
| `scalesim_kernel.py` | With `--scalesim`: runs SCALE-Sim for the program's GEMM and turns its DRAM traces into the accelerator phase's records |
| `gemm_pipeline.c` | Per batch: the CPU writes A and B, `gemm_kernel` (the accelerator phase) computes C = A x B, and the CPU reduces C into its own `row_sum` |
| `golden-lackey.txt`, `golden.trace` | A hand-written Lackey log and the trace it must convert to |
| `test_real_trace.py` | Tests, run by `make workload-test` and `make model-test` |

```sh
make real-trace                                     # gemm_pipeline 32 4 into runs/real/gemm_pipeline/
make real-trace REAL_SCALESIM=1                     # the same with SCALE-Sim, into runs/real/gemm_pipeline-scalesim/
make real-trace REAL_ARGS="64 3" REAL_TRACE_DIR=~/claude-scratch/gemm64
make model-run MODEL_CONFIG=configs/workloads/workloads-small.yml \
  MODEL_TRACE=runs/real/gemm_pipeline/trace MODEL_TRACE_MANIFEST=runs/real/gemm_pipeline/manifest.json
```

`REAL_CONFIG` (default `configs/workloads/workloads-small.yml`) supplies
`line_bytes`, `memory_bytes`, `agent_count` and `cpu_agents`, as for the
generators; the trace replays unchanged in every mode. `REAL_SEED` picks the
write values. Neither the Lackey log nor the trace is held in memory: the
converter reads the log from a pipe and writes each record as it builds it
(`gemm_pipeline 32 4` logs about 1.6 million lines and gives 280,000 records),
so memory grows with the footprint, not the trace length.
The directory also gets the compiled `program` and its output `program.out`
(a checksum). A failed run (compile, program, Valgrind, SCALE-Sim or
conversion) writes no file there.

## Markers

A program prints markers with `VALGRIND_PRINTF` from `<valgrind/valgrind.h>`.
Lackey writes them into its log in order with the memory accesses, as lines
starting `**pid** DGC`; outside Valgrind they do nothing. Each is a compiler
barrier, so no buffer access moves across one.

| Marker | Meaning |
| --- | --- |
| `DGC BUF name address bytes owner` | A buffer: its address (`%p`), size, and `shared` or the one agent (a decimal ID) allowed to touch it. Every buffer is declared before the first `PHASE` |
| `DGC PHASE agent` | The accesses that follow are this agent's (0 to `agent_count` - 1) |
| `DGC WINDOW BEGIN name`, `DGC WINDOW END name` | A measurement window; windows do not nest or repeat a name |
| `DGC END` | The traced part is over; required, so a program that stops early fails conversion |

Conversion fails on any other log line except Valgrind's own (`==pid==`), on an
access to a buffer before the first `PHASE`, on an access that straddles a
buffer's edge, on an agent touching another agent's private buffer, and on a
trace that would break either [handoff rule](../generators/README.md#trace-statistics)
of the generators (the converter builds the trace with their `TraceBuilder`).
Errors name the log line.

## Which accesses become records

- Loads become READ, stores WRITE, and Lackey's modify (`M`, such as an `add` to
  memory) a READ then a WRITE.
- An access is cut into naturally aligned pieces of 1, 2, 4 or 8 bytes, so a
  16-byte vector load becomes two 8-byte READs and an unaligned 4-byte load at
  offset 1 becomes three READs (1, 2, 1 bytes).
- Only accesses inside declared buffers are kept. Instruction fetches, the
  stack, the C library's data and everything after `DGC END` (such as `free()`
  writing its lists into the buffers) are dropped and counted in the
  manifest's `filter_statistics`. This is a project simplification: those
  accesses still occupy real caches.

## Buffer placement

The trace's 32-bit model memory cannot hold the program's 64-bit addresses, so
each buffer moves. Every address keeps its offset within its 4096-byte page, so
the program's line and region alignment survives (for regions up to a page).
Buffers are placed in address order. The first starts in model page 0. A buffer
that begins in the page where the previous one ends keeps its real distance
from it, so neighbouring allocations still share lines, regions and pages as
they did. Any other buffer starts in the first page after the previous one
ends. A real system maps each page to an arbitrary physical frame; keeping
neighbours together is a project simplification, like contiguous huge pages.

## HANDOFFs

At a `PHASE` that changes the agent, the ending agent hands every shared buffer
it wrote since its last handoff to the next phase's agent: one HANDOFF per
buffer, over the buffer's whole lines, in table order. This is how offload
software publishes buffers (flush the inputs before launching the kernel,
invalidate the outputs after it), so in software mode it also invalidates the
consumer's unchanged lines of a handed buffer. Private buffers are never handed
over. Only the next phase's agent receives the handoff, so a third agent reading
the data later fails conversion; `gemm_pipeline` uses two agents. Elliot chose
both rules (2026-11-15): whole buffers, as offload code flushes them; next agent
only until a program with three or more agents needs more (then: every agent
that reads the buffer before it is written again).

The manifest lists each phase as `first_seq`, `end_seq` (half open) and
`handed_over`; a phase's HANDOFFs are its last records.

## Windows

The manifest records each window as its name, `first_seq` and `end_seq`: the
seq of the next record after the `BEGIN` and `END` markers, so a window is the
records `first_seq` to `end_seq` - 1. Nothing uses them yet. They are there for
warming up by prefix subtraction: replaying records 0 to `first_seq` - 1, and
then 0 to `end_seq` - 1, gives two counter sets whose difference is the
window's, because replay is deterministic and counters accumulate (the peak
occupancy counters do not subtract). `gemm_pipeline`'s window
`steady` starts after the first batch.

A phase's HANDOFFs are its last records, written when the next `PHASE` marker
changes the agent. So a `WINDOW BEGIN` placed just before a phase change puts the
ending phase's HANDOFFs inside the window. Place `BEGIN` after the `PHASE`
marker to measure from the new phase's first access.

## Accelerator phases from SCALE-Sim

Status: accepted (Elliot, 2026-11-15), implemented in `scalesim_kernel.py`.

With `--scalesim` (`make real-trace REAL_SCALESIM=1`), Lackey still traces the
whole program, but the accesses it logs in an accelerator phase (an agent of
`cpu_agents` or above) are dropped and counted as
`accelerator_accesses_replaced`. Each `PHASE` marker that starts an accelerator
phase emits SCALE-Sim's records for the program's GEMM instead, before
anything else in the phase. The [HANDOFF](#handoffs) rules are unchanged: the
stream writes C, so the accelerator hands C back to the CPU. `SCALESIM_PROGRAMS`
in `real_trace.py` gives each program's GEMM; `gemm_pipeline N` is
M = N = K = N, with A (M x K), B (K x N) and C (M x N) row-major floats.

**The accelerator.** SCALE-Sim (version pinned in `requirements.txt`) runs once
per trace, since every batch has the same shape: an 8 x 8 output-stationary
systolic array with 1 KB of SRAM scratchpad per operand (A, B and C), half of
each active while the other half prefetches. SCALE-Sim counts one word per
element, so a scratchpad holds 1024 floats, 512 in its active half. At the
default N = 32 each operand is 1024 elements, more than the active half, so
SCALE-Sim refetches A four times; at N = 8 everything fits and each element is
read once. The
configuration text is in `scalesim_kernel.py` and the manifest. Its estimate
mode (`InterfaceBandwidth = CALC`) is used because the user-bandwidth mode of
3.0.0 never fetches some elements.

**Only DRAM-side traffic reaches the trace.** The array reads its operands
from its private scratchpads, which the directory never sees; only the
scratchpads' fills from memory and the drains of C are memory requests. This is
the standard model of an accelerator with software-managed scratchpads (a DMA
engine moves data in and out). A real one would issue those DMA requests
through an I/O-coherent port, or after the driver flushed the CPU caches; here
they are the accelerator agent's own READs and WRITEs through its cache.

**Mapping.** Each SCALE-Sim operand maps onto a buffer by matrix element, not
by raw address: ifmap element m\*K + k is A[m][k], ofmap element m\*N + n is
C[m][n], and filter element n\*K + k is B[k][n], because SCALE-Sim stores the
filter column-major while the program's B is row-major. Element i of a buffer
is at byte 4i. Addresses SCALE-Sim pads its trace rows with (-1, and 1) are
dropped and counted.

**Records.** SCALE-Sim's DRAM trace has one row per cycle: the elements that
cycle moves. The three streams are merged by cycle, with ifmap, then filter,
then ofmap within a cycle. Each line a row touches becomes one record, in the
order of the row's first element in that line: a 4-byte READ of that element
for A and B, a 4-byte seeded WRITE for C. Cycle numbers are then dropped, since
the trace has no time. The conversion fails unless every A and B element is
read, every C element is written exactly once, and the read counts match
SCALE-Sim's own report. Project simplifications: one record per line per cycle
rather than DMA bursts, and a C line that SCALE-Sim drains in pieces is written
once per piece, 4 bytes at a time, with the rest of the line unchanged.

## Manifest

`manifest.json` has the generator manifest's fields, so `run_model.py` checks it
the same way, with `synthetic: false`, `pattern` set to the program name
(`<program>_scalesim` with `--scalesim`) and `generator_version` to the
converter's. It adds `program` (source, source and binary SHA-256, compiler
version and flags, arguments, output SHA-256), `tracer` (the Valgrind tool,
version and command), `buffers` (real address, size, owner and model address),
`phases`, `windows`, `filter_statistics` and the generators'
[trace statistics](../generators/README.md#trace-statistics). With `--scalesim`
it also has `accelerator_model`: SCALE-Sim's version and numpy's, its command,
configuration and topology text, the GEMM shape, each DRAM trace's SHA-256 and
size, and per stream the elements kept, padding dropped and records made.
