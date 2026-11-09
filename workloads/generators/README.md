# Trace generators

Python scripts generate synthetic memory accesses in [trace v1 format](../../docs/trace-format.md).
A seed makes each trace repeatable. These patterns approximate how applications
access memory; they do not execute the applications.

| File | Role |
| --- | --- |
| `dgtrace.py` | Places buffers in memory, chooses repeatable random values, and checks each operation before adding it to the trace |
| `generate.py` | Reads a preset, run configuration, and seed; writes `trace` and `manifest.json` (generation details) in a new `runs/` directory |
| `handoff.py`, `bulk_shared.py`, `gemm.py`, `llm_decode.py` | The four patterns; each module docstring states its simplifications |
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

Simplifications:

- `gemm` values are random, not products. Each A and B tile is loaded once
  per k-tile and each C element is written once (register accumulation).
- `llm_decode` has no layers or attention math; prefill writes the KV cache
  without reading weights, and the KV cache stays private to the
  accelerator.
- Operations run one at a time, like all v1 traces.

`tiny` presets fit [default.yml](../../configs/default.yml);
`small` presets are meant for [workloads-small.yml](../../configs/workloads-small.yml)
(sizes for initial testing, not an equal-storage comparison). From the run config the
generator reads only `line_bytes` and `memory_bytes`, so one trace replays
unchanged in every mode.

The seed picks write values in every pattern. In `bulk_shared` it also picks
which shared line each shared access targets; it uses a separate random sequence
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
see the [task log](../../docs/task-log/2026-10-to-2026-11-05.md) for all four).
`make workload-test WORKLOAD_SLOW=1` replays them too.
