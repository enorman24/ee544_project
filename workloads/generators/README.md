# Trace generators

Python scripts generate synthetic memory accesses in [trace v1 format](../../docs/trace-format.md).
A seed makes each trace repeatable. These patterns approximate how applications
access memory; they do not execute the applications.

| File | Role |
| --- | --- |
| `dgtrace.py` | Places buffers in memory, chooses repeatable random values, and checks each operation before adding it to the trace |
| `generate.py` | Reads a preset, run configuration, and seed; writes `trace` and `manifest.json` (generation details and [trace statistics](#trace-statistics)) in a new `runs/` directory |
| `handoff.py`, `bulk_shared.py`, `gemm.py`, `llm_decode.py`, `sparse_gather.py`, `flag_queue.py`, `read_shared.py`, `random_stress.py` | Eight synthetic patterns (`random_stress.py` is pattern `random`; a file named `random.py` would shadow Python's library). Each module docstring states its simplifications. `random` is a verification stress test, not a workload for comparing modes |
| `spmv.py`, `bfs.py`, `realdata.py` | The two real-data patterns `spmv` and `bfs` (see [Real-data patterns](#real-data-patterns)); `realdata.py` fetches, verifies, and strictly parses their inputs |
| `presets/<pattern>-<size>.yml` | Workload settings, such as buffer sizes and loop counts; every parameter is required |
| `test_generators.py` | Tests, run by `make workload-test` and `make model-test` |

```sh
make workload-gen WORKLOAD_PRESET=handoff-tiny WORKLOAD_SEED=0
make workload-run WORKLOAD_PRESET=gemm-small \
  WORKLOAD_CONFIG=configs/workloads-small.yml WORKLOAD_SEED=3
```

`workload-run` generates a trace, runs it through the model, and saves the
generation details in `result.json` under `provenance.trace_generator`. The
runner checks that those details match the trace, line size, and operation
counts, and that the trace is labeled synthetic. See [metrics](../../docs/metrics.md#model-result-format-v1)
for the exact fields and checks.

## Real-data patterns

`spmv` (sparse matrix-vector multiply) and `bfs` (breadth-first search) use a real
input for the data structure; our code still generates the access pattern, so
manifests say `synthetic: true`. Their other values are computed, not random:
`spmv` writes float64 sums of the matrix values times x, and normalizes y into the next x;
`bfs` writes real CSR indices, levels, and queue entries. The module docstrings give the
CPU/accelerator split. Both split work the same way: the CPU builds the data and does
the serial step between phases, and the accelerator does the irregular gathers.

| Pattern | Input (pinned by SHA-256) | Preset knobs | Selection |
| --- | --- | --- | --- |
| `spmv` | Harwell-Boeing `west0479`, 479x479, 1910 nonzeros ([Matrix Market](https://math.nist.gov/pub/MatrixMarket2/Harwell-Boeing/chemwest/west0479.mtx.gz); the SuiteSparse file host refused downloads from the lab network) | `rows`, `iterations` | leading `rows` x `rows` block |
| `bfs` | SNAP `ca-GrQc`, 5242 vertices ([SNAP](https://snap.stanford.edu/data/ca-GrQc.txt.gz)) | `vertices` | first `vertices` vertices of a BFS from the highest-degree vertex (ties lowest id), induced subgraph, relabeled in search order; the search runs from vertex 0 |

```sh
make workload-fetch   # once: downloads into workloads/data/ (ignored by git) and checks SHA-256
```

Generation never downloads. A missing or modified file stops it with a message, and
the manifest's `input_data` records the file name, URL, SHA-256, selection rule, and
sizes. Tests that need the files skip with the same instruction.

Simplifications: `spmv` normalizes by the largest magnitude of y, so the CPU's
reduction is a read of all of y; the preset matrix is the whole 479x479 matrix in `small`
and a 48x48 block in `tiny`. `bfs` runs on an undirected, deduplicated subgraph (a dense
prefix of the original, not the whole collaboration network) and uses no seed: its
trace is fixed by the graph. A `spmv` seed picks the starting vector. Real-data writes
(indices, sums) may equal the bytes they replace, unlike random writes.

## Trace statistics

While building a trace, the generator records which lines each agent READs or
WRITEs and saves `trace_statistics` in `manifest.json` (never by reading the trace
back). HANDOFF records are not counted.

| Field | Meaning |
| --- | --- |
| `region_lines` | The run configuration's `region_lines`. Every region field below depends on it; the trace does not |
| `lines_touched`, `lines_touched_by_agent`, `lines_touched_by_both` | Distinct lines used: total, `[CPU, accelerator]`, and by both |
| `regions_touched`, `regions_touched_by_both` | Distinct regions with a touched line, and with a line touched by each agent |
| `regions_touched_by_both_without_shared_line` | Regions both agents use but never through the same line: where region mode false-invalidates |
| `mean_lines_per_region`, `max_lines_per_region` | Over the touched regions |

Two comparison variants are presets: `bulk_shared-small-interleave0` (private
arrays contiguous, so no region holds both agents' private lines) and
`flag_queue-small-separate` (`separate_control` 1).

Simplifications:

- `gemm` values are random, not products. Each A and B tile is loaded once
  per k-tile and each C element is written once (register accumulation).
- `llm_decode` has no layers or attention math; prefill writes the KV cache
  without reading weights, and the KV cache stays private to the
  accelerator.
- `sparse_gather` lookups are uniformly random, not skewed like real
  embedding traffic; the CPU updates one element of each updated line.
- `flag_queue` drains each batch before the next, so the ring never fills
  (`batch` <= `slots`); head and tail hold random values, not counts.
  `separate_control` 0 puts head and tail in the ring's allocation (control and
  data share regions); 1 puts them in their own aligned allocation. Only the 0
  tiny preset is in `make rtl-test`.
- `read_shared` reads never overlap in time; an update writes one element of
  each updated line. `update_every: 0` turns updates off.
- `random` has no application behavior: every choice is seeded and a
  single-line HANDOFF precedes each access to a line the other agent wrote last.
- Operations run one at a time, like all v1 traces.

`tiny` presets fit [default.yml](../../configs/default.yml) and, for
generation, every config with 64 KiB memory and 64 B lines (`make rtl-test`
generates with `default.yml` and replays on the small-capacity variants);
`small` presets are meant for [workloads-small.yml](../../configs/workloads-small.yml)
(sizes for initial testing, not an equal-storage comparison). The trace uses only
`line_bytes` and `memory_bytes` from the run config, so one trace replays
unchanged in every mode; `region_lines` only feeds the trace statistics.

The seed picks write values in every synthetic pattern (`spmv` and `bfs` compute theirs). In `bulk_shared` it also picks
which shared line each shared access targets; in `sparse_gather` the lookup and
update addresses; in `read_shared` the updated lines; in `random` every choice.
These use a separate random sequence from the values. `flag_queue` addresses
do not depend on the seed. Each write value differs from the bytes it replaces, so a copy
stale by one write never matches. An older value can recur, with probability
1/2^(8·size) per write. READs carry their expected values, which the model's
scoreboard checks. The preset file name is recorded in the manifest, not in
the trace, so renaming a preset doesn't change its traces.

PyYAML reads the run config more leniently than the flat-subset C++ parser
does. A config the model rejects can still generate a trace; replay then fails.

Generation fails if a trace would break either handoff rule (per line):

1. An agent may read or write a line last written by another agent only after a
   HANDOFF from that writer covering the line, issued after the write.
2. A HANDOFF may not cover a line the consumer wrote and has not yet published.

`interleave_lines` in `bulk_shared` places the two agents' private data in
alternating k-line blocks. With regions larger than k lines, every region holds
both agents' lines even though no line is shared.

By default the tests replay only the tiny presets through `model_runner`. By
default the model runs its full check (invariants and all of memory) after every
record, so the small presets still take seconds to a minute (`handoff-small`
about 4.4 s, `bulk_shared-small` about 13.5 s on 2026-11-13; the
[task log](../../docs/task-log/2026-10-to-2026-11-05.md) has the earlier times).
`make workload-test WORKLOAD_SLOW=1` replays them too.

For comparison runs, `make workload-run WORKLOAD_FULL_CHECK_EVERY=1000` runs the
full check every 1000 records and on the last (`handoff-small` about 0.06 s,
`bulk_shared-small` about 0.22 s). The records in between still check
completion, read data, READ literals, and the lines each record touched. A
corruption elsewhere is found at the next full check, so it is reported later.
The value is saved in `result.json` as `provenance.full_check_every`.
