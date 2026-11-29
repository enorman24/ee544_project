# Real-program traces

Status: accepted (Elliot, 2026-11-15) and implemented in `real_trace.py`: the
rules below (markers, buffer table, placement, HANDOFFs, windows) and the
`synthetic: false` manifest in
[metrics](../../docs/metrics.md#model-result-format-v1). The
[SCALE-Sim accelerator phases](#accelerator-phases-from-scale-sim) are accepted
and implemented too. [GEMM markers](#gemm-markers),
[pinned inputs](#pinned-inputs) and [LLM decode](#llm-decode) are proposed
(R3, 2026-11-15) and implemented; they wait for Elliot. `make compare` does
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
| `llama_decode.c` | LLM token decode built on llama2.c's `run.c` ([LLM decode](#llm-decode)) |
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
| `DGC GEMM M N K` and per operand `buffer offset row_stride col_stride` | In an accelerator phase, a GEMM the phase runs ([GEMM markers](#gemm-markers)) |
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
`accelerator_accesses_replaced`. SCALE-Sim's records for each of the phase's
GEMMs stand in for them, at the phase's [GEMM markers](#gemm-markers). A program
that prints none has its GEMM in `PROGRAMS` in `real_trace.py`, emitted when a
`PHASE` marker starts an accelerator phase, before anything else in the phase:
`gemm_pipeline N` is M = N = K = N, with A (M x K), B (K x N) and C (M x N)
row-major floats. The [HANDOFF](#handoffs) rules are unchanged: the stream
writes C, so the accelerator hands C back to the CPU.

**The accelerator.** SCALE-Sim (version pinned in `requirements.txt`) runs once
per GEMM shape; a GEMM that repeats (the same weights every token) reuses its
records. It models an 8 x 8 output-stationary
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
filter column-major. The GEMM's operand layout then places each element in its
buffer (for `gemm_pipeline`, element i of a row-major matrix at byte 4i).
Addresses SCALE-Sim pads its trace rows with (-1, and 1) are dropped and
counted.

**Records.** SCALE-Sim's DRAM trace has one row per cycle: the elements that
cycle moves. The three streams are merged by cycle, with ifmap, then filter,
then ofmap within a cycle. Each model-address line a row touches becomes one record, in the
order of the row's first element in that line: a 4-byte READ of that element
for A and B, a 4-byte seeded WRITE for C. Cycle numbers are then dropped, since
the trace has no time. The conversion fails unless every A and B element is
read, every C element is written exactly once, and the read counts match
SCALE-Sim's own report. Project simplifications: one record per line per cycle
rather than DMA bursts, and a C line that SCALE-Sim drains in pieces is written
once per piece, 4 bytes at a time, with the rest of the line unchanged.

## GEMM markers

Status: proposed for Elliot (R3, 2026-11-15); implemented.

`DGC GEMM M N K` is followed by `buffer offset row_stride col_stride` for A
(M x K), B (K x N) and C (M x N): element [r][c] of an operand is element
offset + r \* row_stride + c \* col_stride of its buffer, counted in 4-byte
floats. So `llama_decode`'s weight matrix W (d x n, row-major), multiplied by
a vector, is B = W^T at row stride 1 and column stride n, and an attention
head's keys are B[i][t] = key_cache[t \* kv_dim + head offset + i], at row
stride 1 and column stride kv_dim. A marker is allowed only in an accelerator
phase. Each operand must lie inside its declared buffer, which the phase's
agent may use; offsets are at least 0 and strides at least 1.

The markers are checked in both modes, one GEMM at a time: the lines a GEMM's
operands lie in must equal the lines Lackey saw the CPU's kernel touch from
its marker to the next marker or the end of the phase, and C's lines the lines
the kernel wrote; otherwise conversion fails, naming the GEMM and the first line
that differs. So a program prints each marker just before the code that
computes that GEMM. This catches a marker with a wrong buffer, offset or
stride, or two GEMMs' operands swapped, which SCALE-Sim's own checks cannot
(they cover only its index space). It cannot catch a mistake that covers the
same lines, such as a square matrix marked transposed. With `--scalesim`,
accesses to buffers in an accelerator phase before its first GEMM fail too,
since their work would vanish. The same check runs on `gemm_pipeline`'s GEMM
with `--scalesim`.

## Pinned inputs

Status: proposed for Elliot (R3, 2026-11-15); implemented.

A program built on downloaded files lists them in `PROGRAMS` with their
SHA-256. `--inputs DIR` names the directory that holds them; the converter
checks every hash before compiling and fails on a missing or different file,
puts DIR on the compiler's include path, and records each file's hash and size
in the manifest's `program.inputs`. The downloads are untrusted data: they stay
outside the repository (never committed), and only their hashes are pinned
here. The program's arguments name the files it reads.

## LLM decode

Status: proposed for Elliot (R3, 2026-11-15); implemented in `llama_decode.c`.

`llama_decode CHECKPOINT TOKENIZER STEPS SEED` decodes STEPS tokens, starting
from BOS (no prompt), with Andrej Karpathy's
[llama2.c](https://github.com/karpathy/llama2.c) and its stories260K model, a
Llama 2 architecture trained on TinyStories: dim 64, 5 layers, 8 query heads
sharing 4 key/value heads (head size 8), FFN hidden size 172, vocabulary 512.
It includes llama2.c's `run.c` for model loading, the tokenizer and the
sampler (temperature 1.0, top-p 0.9, seeded with SEED), and restates its
`forward()` with markers. Unlike `run.c` it does not stop when it samples
BOS, so every run decodes STEPS tokens; otherwise its text equals unmodified
`run.c`'s for the same seed and step count. The repository holds this derived
code (under llama2.c's MIT notice, in the file) but not `run.c` or the model.

```sh
# small-2m.yml: configs/workloads/workloads-small.yml with memory_bytes: 2097152 (see Buffers)
make llama-trace LLAMA_DIR=~/claude-scratch/ee544/r3/download LLAMA_CONFIG=small-2m.yml
make workload-test LLAMA_DIR=~/claude-scratch/ee544/r3/download   # adds the llama tests
```

`make llama-trace` decodes 8 tokens (`LLAMA_STEPS`) with sampler seed 7
(`LLAMA_SAMPLER_SEED`; `REAL_SEED` still picks the write values) into
`runs/real/llama_decode-scalesim`: about 1.9 million records (57 MB) in about
30 seconds. `LLAMA_SCALESIM=0` keeps the CPU's kernels as the accelerator's
accesses (about 4.3 million records).

| File | Source | Bytes | SHA-256 | License |
| --- | --- | ---: | --- | --- |
| `run.c` | `https://raw.githubusercontent.com/karpathy/llama2.c/350e04fe35433e6d2941dce5a1f53308f87058eb/run.c` | 38,545 | `9c4f2d5c6ae01b71726d1cc37530d71e60bff0ec7cc012565f16a43c1ca658bd` | MIT (the repository's `LICENSE`) |
| `stories260K.bin` | `https://huggingface.co/karpathy/tinyllamas/resolve/main/stories260K/stories260K.bin` | 1,056,540 | `b0a507e7ad0f626624f17112325e66691f9076d622e1d3274d103d00299f2696` | MIT (model card) |
| `tok512.bin` | `https://huggingface.co/karpathy/tinyllamas/resolve/main/stories260K/tok512.bin` | 6,227 | `037cb335abb25d1fa9e8ecae30ed2a3a8ace9302862ebcdc05d51a6bbb10c312` | MIT (model card) |

Download them with `curl -fL -o FILE URL` into a new directory outside the
repository. stories260K is used rather than stories15M (60,816,028 bytes):
decode reads every weight once per token, and the trace holds about one record
per weight read (see Records above), so stories15M would give about 13 million
records per token and need 64 MB of model memory, against about 230,000 records
and 2 MiB here.

**Phases.** The accelerator runs every matrix multiply, the CPU everything
else. Per token: the CPU looks up the embedding; per layer, the CPU's RMSnorm,
then the accelerator's Q, K and V projections (K and V write the layer's KV
cache row), the CPU's RoPE, the accelerator's attention scores, the CPU's
softmax, the accelerator's attention output and output projection, the CPU's
residual add and RMSnorm, the accelerator's W1 and W3, the CPU's SwiGLU, the
accelerator's W2, and the CPU's residual add; then the CPU's final RMSnorm, the
accelerator's classifier (the embedding table, shared), and the CPU's sampling,
which sorts candidates in its private `probindex`. That is 52 phases and 116
GEMMs per token. Window `steady` starts at the second token.

**Attention as GEMMs.** Per head h, the scores are C (1 x (pos+1)) = q_h
(1 x 8) x K_h^T, with the 1/sqrt(8) scale fused, and the output is C (1 x 8) =
att_h (1 x (pos+1)) x V_h, both read in place from the KV cache. `run.c`
computes each head's scores, softmax and output in turn; `llama_decode` runs
all heads' scores, then all softmaxes, then all outputs, which computes the
same values with three phases instead of three per head.

**Buffers.** Each weight tensor is one buffer (`wq`, `wk`, ... over all
layers; the RMSnorm weights private to the CPU, the matrix weights to the
accelerator), as are the activations, which are shared; each layer's key and
value caches are their own buffers, so a HANDOFF covers one layer's cache. The
KV cache and score buffers are allocated for STEPS positions rather than the
model's 512, so the footprint is about 1.06 MB, which does not fit
`workloads-small`'s 1 MB: use a copy with `memory_bytes: 2097152`, which
changes no counter (only the bound on addresses).

Simplifications, each a project choice unless marked:

- The split between CPU and accelerator follows SCALE-Sim, which models only
  GEMMs. A real NPU or GPU also runs RMSnorm, RoPE, softmax and SwiGLU,
  usually fused into the neighbouring matrix multiply, so its activations
  rarely cross to the CPU; here the activations cross ten times per layer,
  which overstates CPU-accelerator sharing.
- Attention is per-head GEMV pairs on a systolic array; real decode kernels
  (FlashAttention-style) fuse scores, softmax and output on chip.
- Decode is matrix-vector work (M = 1): an 8 x 8 output-stationary array
  uses one row, and every weight is read once per token. That memory-bound
  shape is standard for single-batch decode; the array size is SCALE-Sim's.
- One token at a time with batch 1 and no prompt prefill; a real server
  batches requests, which turns the weight reads into GEMMs with reuse.
- Weights are float32 (the checkpoint's format); deployed models are
  usually quantized to 8 or 4 bits, which shrinks the weight traffic.

## Manifest

`manifest.json` has the generator manifest's fields, so `run_model.py` checks it
the same way, with `synthetic: false`, `pattern` set to the program name
(`<program>_scalesim` with `--scalesim`) and `generator_version` to the
converter's. It adds `program` (source, source and binary SHA-256, compiler
version and flags, arguments, output SHA-256, and the [pinned
inputs](#pinned-inputs) if any), `tracer` (the Valgrind tool, version and
command), `buffers` (real address, size, owner and model address), `phases`,
`windows`, `filter_statistics` and the generators'
[trace statistics](../generators/README.md#trace-statistics). With `--scalesim`
it also has `accelerator_model`: SCALE-Sim's version and numpy's, its command
and configuration, and per GEMM shape (`gemms`, in the order first run) the
shape and topology text, each DRAM trace's SHA-256 and size, per stream the
elements kept and padding dropped, and the instances run and records made.
