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
| `presets/<pattern>-<size>.yml` | Workload settings, such as buffer sizes and loop counts; every parameter is required. Sizes are `tiny`, `small` and `headline` (see [Headline presets](#headline-presets)) |
| `test_generators.py` | Tests, run by `make workload-test` and `make model-test` |

```sh
make workload-gen WORKLOAD_PRESET=handoff-tiny WORKLOAD_SEED=0
make workload-run WORKLOAD_PRESET=gemm-small \
  WORKLOAD_CONFIG=configs/workloads/workloads-small.yml WORKLOAD_SEED=3
```

`workload-run` generates a trace, runs it through the model, and saves the
generation details in `result.json` under `provenance.trace_generator`. The
runner checks that those details match the trace, line size, and operation
counts, and that the trace is labeled synthetic. See [metrics](../../docs/metrics.md#model-result-format-v1)
for the exact fields and checks.

## Agents and roles

A run configuration's `agent_count` (2 through 16) and `cpu_agents` set how many
agents a trace uses and which are CPUs: agents 0 to `cpu_agents` - 1 are CPUs, the
rest accelerators. The generator decides what each role does; the trace itself
only names agents. Every preset works at any agent count that its buffers fit in
`memory_bytes`, and two agents with one CPU give exactly the traces the patterns
produced before they knew about more agents (the tests pin their hashes).

With C CPUs and X accelerators, every pattern keeps its idea and spreads the work
as follows. "Slices" are nearly equal runs of whole lines (longer ones first), one
per agent of the group. A pattern that needs an accelerator stops with an error
when `cpu_agents` equals `agent_count`.

| Pattern | What each role does at C CPUs and X accelerators |
| --- | --- |
| `handoff` | Data-parallel. Each CPU writes its slice of `in` and hands it to every accelerator. Each accelerator reads all of `in`, writes its own `out` buffer (`out_bytes` each) and hands it to every CPU. Every CPU reads every output |
| `bulk_shared` | Every agent is alike: each streams its own private array, and all use the one shared buffer under single-line handoffs. Interleaved private blocks go round-robin over all agents (so a region of more than `interleave_lines` lines holds several agents' lines). Works with no accelerator |
| `gemm` | CPUs write A and B in slices and hand each slice to every accelerator. C tiles go to the accelerators in turn; a C line shared by tiles of two accelerators is handed from one to the other before the second writes it. Every CPU reads all of C |
| `llm_decode` | Accelerators shard the model (tensor parallel): each streams its slice of the weights, keeps its slice of every KV entry in its own region and writes its slice of `io_out`. CPUs write the weights in slices; step t is served by CPU t mod C, which writes `io_in` (handed over from the previous step's CPU) and reads `io_out`. An accelerator gets a KV region only if its slice of a KV entry is at least a line |
| `sparse_gather` | CPUs write the table in slices. The accelerators split each step's lookups (6, 6, 5 for 17 over three) and each writes its slice of `out`. CPU j mod C writes the j-th update of a step (after a handoff of the line from its previous writer, if another CPU), and the CPU numbered step mod C reads `out`. The seeded lookups and updates are the same addresses at every agent count |
| `flag_queue` | One queue (head, tail, ring) for every CPU and accelerator pair, CPU producing and accelerator consuming. Queues take turns batch by batch; `messages` counts per queue, so traffic grows with C x X |
| `read_shared` | CPUs write the data in slices and hand each to every other agent. Every agent, CPU or accelerator, reads the whole buffer in every pass, in agent order. CPU j mod C writes the j-th updated line of a pass and hands it to every other agent. Works with no accelerator |
| `random` | Every agent is alike: each operation picks one of the `agent_count` agents at random. Works with no accelerator |
| `spmv` | CPUs write the CSR arrays and x in contiguous blocks of elements and hand them to every accelerator. Accelerators take contiguous blocks of rows and write their part of y. Every CPU reads all of y (each computes the same scale) and writes its block of the next x. A line shared by two blocks is handed from one writer to the other before the second writes it |
| `bfs` | CPUs write the CSR arrays in blocks; CPU 0 seeds the search. Accelerators take contiguous blocks of each frontier in turn, each with its own `discovered` queue; a level-array line is handed from one accelerator to another whenever the second touches a line the first wrote last. CPU (level mod C) reads all queues, sorts them into the next frontier and hands it to every accelerator; CPU 0 reads the final levels |

Where C = 1 and X = 1 these are the two-agent descriptions in each module's
docstring. A role never touches data its pattern gives only to the other role, so
a trace's agents show the split: for example `llm_decode` accelerators never
write `io_in`.

## Real-data patterns

`spmv` (sparse matrix-vector multiply) and `bfs` (breadth-first search) use a real
input for the data structure; our code still generates the access pattern, so
manifests say `synthetic: true`. Their other values are computed, not random:
`spmv` writes float64 sums of the matrix values times x, and normalizes y into the next x;
`bfs` writes real CSR indices, levels, and queue entries. The module docstrings give the
CPU/accelerator split, and [Agents and roles](#agents-and-roles) what they do with more agents. Both split work the same way: the CPU builds the data and does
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

## Headline presets

The `headline` presets size the footprints for [0007](../../docs/decisions/0007-realism-pass.md)
row 14: 4 CPUs with 4096-line caches, 1 accelerator with 16384 lines, regions of
16 lines. [workloads-headline.yml](../../configs/workloads/workloads-headline.yml) is the run
configuration they need (5 agents, 16 MiB of memory); the generators read only its
line size, memory size and agent roles. Each trace is a million-odd records
(8-byte accesses make 8 records per line), so a CPU's footprint is the lines it
touches, not the records.

| Preset | Footprint | Records | Trace size | Lines touched by a CPU / the accelerator |
| --- | --- | --- | --- | --- |
| `handoff-headline` | `in` 24576 lines (1.5x the accelerator cache), 6144 written per CPU; `out` 4096 lines | 1114128 | 51 MB | 20480 / 57344 |
| `bulk_shared-headline` | 8192-line private array per agent, twice | 1339496 | 57 MB | 8256 / 8256 |
| `gemm-headline` | A, B, C of 8192 lines each; 64x64 tiles | 983052 | 45 MB | 12288 / 24576 |
| `llm_decode-headline` | 24576 weight lines streamed 4 times | 990543 | 45 MB | 6176 / 24752 |
| `sparse_gather-headline` | 32768-line table (2x the accelerator cache), 8192 lookups per step | 712987 | 33 MB | 8835 / 32831 |
| `flag_queue-headline` | 4 rings of 8192 lines | 1054208 | 48 MB | 8194 / 32776 |
| `read_shared-headline` | 12288 lines read by all five agents, twice | 1081680 | 49 MB | 12288 / 12288 |
| `random-headline` | 65536-line pool (4x the accelerator cache) | 705994 | 24 MB | 31621 / 31791 |

Every CPU touches more lines than its cache holds. The accelerator exceeds its
cache in all but `bulk_shared` (each agent gets the same array size, which
`bulk_shared` fits in the 16384-line cache) and `read_shared` (the data fits it on
purpose, so the second pass hits). There are no `spmv` or `bfs` headline presets: their
pinned inputs (479x479, 5242 vertices) are a few hundred lines. Generation takes 2 to 3 seconds
and up to about 0.6 GB of memory (the trace is built in memory). Run headline presets
with `WORKLOAD_FULL_CHECK_EVERY=1000`, as in `make workload-run
WORKLOAD_PRESET=gemm-headline WORKLOAD_FULL_CHECK_EVERY=1000`: that generates and replays one in 5 to 11
seconds, while the default full check after every record did not
finish `random-headline` in 180 seconds. The result records the interval as `full_check_every`.
Only `random-headline` replaces directory entries with this configuration's
32768-entry line table; the others fit it.

## Trace statistics

While building a trace, the generator records which lines each agent READs or
WRITEs and saves `trace_statistics` in `manifest.json` (never by reading the trace
back). HANDOFF records are not counted.

| Field | Meaning |
| --- | --- |
| `region_lines` | The run configuration's `region_lines`. Every region field below depends on it; the trace does not |
| `lines_touched`, `lines_touched_by_agent`, `lines_touched_by_both` | Distinct lines used: total, per agent (one entry per agent), and by two or more agents |
| `regions_touched`, `regions_touched_by_both` | Distinct regions with a touched line, and with lines touched by two or more agents |
| `regions_touched_by_both_without_shared_line` | Regions two or more agents use but no line in them is touched by more than one agent: where region mode false-invalidates |
| `mean_lines_per_region`, `max_lines_per_region` | Over the touched regions |
| `agent_count`, `cpu_agents` | The run configuration's values |
| `regions_touched_by_agent` | Distinct regions each agent touches (one entry per agent) |
| `lines_touched_by_agent_count`, `regions_touched_by_agent_count` | Entry i is the number of lines (regions) touched by exactly i + 1 agents; `agent_count` entries |
| `lines_touched_by_more_than_one_agent`, `regions_touched_by_more_than_one_agent` | Lines (regions) touched by two or more agents: the same numbers as `lines_touched_by_both` and `regions_touched_by_both`, named for more than two agents |

The manifest also records `agents` (`agent_count` and `cpu_agents`).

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
`small` presets are meant for [workloads-small.yml](../../configs/workloads/workloads-small.yml)
(sizes for initial testing, not an equal-storage comparison); `headline` presets
are meant for [workloads-headline.yml](../../configs/workloads/workloads-headline.yml). The
trace uses only `line_bytes`, `memory_bytes`, `agent_count` and `cpu_agents` from
the run config, so one trace replays unchanged in every mode; `region_lines` only
feeds the trace statistics. A trace made for one agent count and role split needs
a configuration with that agent count: the model rejects agent numbers it does
not have, but cannot tell that the CPUs and accelerators are not the ones the
trace was made for.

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

These are the HANDOFFs [software mode](../../docs/protocol.md#software-baseline-and-explicit-handoff)
needs, so every pattern's trace is valid there with no extra records. Rule 1's
HANDOFF flushes the writer's dirty line and invalidates the reader's stale
copy, including the return handoff before a former producer reads an updated
line. Rule 2 means software mode never rejects a generated HANDOFF: a consumer
holds a dirty line in the range only if it wrote the line after its own last
HANDOFF of it. The tests replay every tiny preset in software mode at two and
four agents. `random` replays there too, but it is a stress test, so it gets
no software column in mode comparisons
([0007](../../docs/decisions/0007-realism-pass.md) row 15).

`interleave_lines` in `bulk_shared` places the agents' private data in
alternating k-line blocks. With regions larger than k lines, every region holds
several agents' lines even though no line is shared.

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
