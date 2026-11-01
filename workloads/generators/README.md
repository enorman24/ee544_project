# Trace generators

Seeded Python generators for synthetic trace v1 workloads. The plan is
[2026-10-31-workload-generators.md](../../docs/superpowers/plans/2026-10-31-workload-generators.md).
These are synthetic access patterns, not application executions.

| File | Role |
| --- | --- |
| `dgtrace.py` | splitmix64 PRNG, buffer layout, and `TraceBuilder` (emit-time guard, expected READ values, handoff-validity checker) |
| `generate.py` | CLI: preset + run config + seed → `trace` and `manifest.json` in a new `runs/` directory |
| `handoff.py`, `bulk_shared.py`, `gemm.py`, `llm_decode.py` | The four patterns; each module docstring states its simplifications |
| `presets/<pattern>-<size>.yml` | Full-YAML parameter sets; every parameter required |
| `test_generators.py` | Tests, run by `make workload-test` and `make model-test` |

```sh
make workload-gen WORKLOAD_PRESET=handoff-tiny WORKLOAD_SEED=0
make workload-run WORKLOAD_PRESET=gemm-small \
  WORKLOAD_CONFIG=configs/workloads-small.yml WORKLOAD_SEED=3
```

`workload-run` generates, then replays through `scripts/run_model.py
--trace-manifest`, so the result's `provenance.trace_generator` is the
manifest. The runner checks the manifest's required fields, `synthetic: true`,
trace hash, line size, agent count, and record counts. It records the
parameters and source hashes as given (see `docs/metrics.md`).

Simplifications:
- `gemm` values are random, not products. Each A and B tile is loaded once
  per k-tile and each C element is written once (register accumulation).
- `llm_decode` has no layers or attention math; prefill writes the KV cache
  without reading weights, and the KV cache stays private to the
  accelerator.
- Every pattern is globally serialized, like all v1 traces.

`tiny` presets fit [oct19-handoff.yml](../../configs/oct19-handoff.yml);
`small` presets are meant for [workloads-small.yml](../../configs/workloads-small.yml)
(bring-up sizes, not an equal-budget comparison). From the run config the
generator reads only `line_bytes`, `memory_bytes`, and `agent_count`, so one
trace replays unchanged in every mode.

The seed picks write values in every pattern. In `bulk_shared` it also picks
which shared line each shared access targets; it uses a separate PRNG stream
from the values. Each write value differs from the bytes it replaces, so a copy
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

By default the tests replay only the tiny presets through `model_runner`. The
model compares all touched memory after every record, so the small presets
take minutes (`handoff-small` about 92 s, `bulk_shared-small` about 234 s;
see TASKS.md for all four).
`make workload-test WORKLOAD_SLOW=1` replays them too.
