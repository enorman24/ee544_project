# Workload Generators Plan (draft)

Status: **approved by Elliot on 2026-11-01**, with the recommended answer to
all 7 questions below. Review gates: A+B, then C+D. **Gate 1 (A+B) is
implemented and reviewed** (2026-11-01). **Gate 2 (C+D) is implemented**
(2026-11-01), with Elliot's approval, and reviewed, with the findings fixed. See "As built"
at the end. Spec:
[trace format v1](../trace-format.md) (accepted),
[configuration v1](../configuration.md) (accepted),
[metrics](../metrics.md) (provenance rules), and the four patterns in
[PROPOSAL.md](../proposal.md). Progress and command outcomes go in
[TASKS](../tasks.md).

## Goal and constraints

Seeded Python generators that emit trace v1 for the four proposal patterns, plus
a manifest that records everything needed to regenerate the trace exactly. The
model's line mode must replay every generated trace without errors.

- Traces are mode-agnostic. One trace replays in line, region, dual, and
  software mode unchanged, so all modes do identical useful work. Nothing in a
  generator depends on `mode`, `region_lines`, or capacity fields.
- Generators only *write* traces. The C++ parser is the only trace parser. To
  validate output, replay it through `model_runner`, not a Python reader.
- No region, dual, or software protocol rules are needed. A HANDOFF is a no-op in
  hardware modes; software-mode replay waits for those rules to be accepted.
- Synthetic access patterns only. Manifests and docs say "synthetic", never
  "GEMM execution" or "LLM inference".
- Python 3.12 from `.venv`, PyYAML only (already pinned), `unittest` like
  `scripts/test_model_runner.py`. Generated traces go to ignored `runs/`.
- Stop for Elliot's review after each stage. Never commit; staging rules from
  AGENTS.md apply.

## Common pieces (`workloads/generators/`)

- `dgtrace.py`: a small library with:
  - **Writer.** Emits the header and records with consecutive `seq`. Checks
    each record while it is emitted: alignment, size in {1,2,4,8}, staying
    inside one line and inside memory, HANDOFF line alignment. This is an
    emit-time guard, not a parser.
  - **PRNG.** splitmix64, about 10 lines. Python's `random` only guarantees
    `random()` stays the same across versions, so a fixed in-repo algorithm
    keeps old seeds reproducible.
  - **Shadow memory.** A byte dictionary that supplies expected READ values and
    picks write values that differ from the current contents, so a stale read
    can't match by accident.
  - **Layout allocator.** Places named buffers at `buffer_align` (default
    4096 B, a page-like constant independent of the run config).
  - **Handoff-validity checker** (rules below). Generation fails on any
    violation.
- `generate.py`: a CLI. Example:
  `generate.py --pattern P --params F.yml --config C.yml --seed S --out-root runs/workloads`.
  It reads only `line_bytes`, `memory_bytes`, and `agent_count` from the flat
  run config, and writes `runs/workloads/<pattern>-<UTC>-<rand>/trace` plus
  `manifest.json`. It refuses to overwrite an existing run directory.
- Parameter presets: `workloads/generators/presets/<pattern>-<size>.yml`. These
  are full YAML, read only by Python. Every parameter is required, with no
  hidden defaults, so the manifest's effective parameters equal the file.
- `manifest.json` records:
  - pattern, `generator_version` (bumped whenever output bytes change for the
    same inputs), and the effective parameters
  - seed, config path and SHA-256
  - trace SHA-256 and byte size, plus record counts by op
  - a SHA-256 of the generator sources, Git commit and dirty flag, Python
    version, argv
  - `synthetic: true` and a one-line description of the pattern
- A `max_records` parameter (required in presets) stops accidental huge traces.

### Handoff-validity checker

[trace-format](../trace-format.md#ordering-and-result-boundary) requires
valid comparison traces to "include every handoff required to make written data
visible to the next reader". The checker makes that concrete per line ℓ:

1. Agent X may READ **or WRITE** ℓ only if X wrote it last, or a
   `HANDOFF Y→X` covering ℓ came after Y's last write to ℓ. Checking writes as
   well forbids two agents writing different bytes of one line without
   synchronizing; software mode would lose one of the updates.
2. A `HANDOFF P→C` may not cover a line that C wrote and has not yet published.
   This mirrors proposed software rule 1 ("reject if the consumer has a dirty
   line in the range"), checked conservatively without a cache model.

The checker uses `line_bytes` only, so it is granularity-independent. Patterns
insert HANDOFFs where the real program would synchronize, such as releasing a
flag or ending a kernel. The checker catches missing ones; it does not insert
them.

## The four patterns

Agent 0 is the CPU and agent 1 is the accelerator. `access_bytes` (≤ 8) is the
width of each load or store.

| Pattern | Phases (one iteration) | Key parameters |
| --- | --- | --- |
| `handoff` (CPU→accelerator data passing) | CPU writes `in`; HANDOFF→acc; acc reads `in`, writes `out`; HANDOFF→CPU; CPU reads `out` | `in_bytes`, `out_bytes`, `iterations`, `buffers` (1 or 2 for double-buffering), `access_bytes` |
| `gemm` (tiled C = A·B, access pattern only) | Init: CPU writes A and B, then HANDOFFs. Per C tile: for each k-tile the acc reads the A and B tiles once (a scratchpad-load model), then writes the C tile once. Then HANDOFF C→CPU and the CPU reads C. Later iterations: CPU rewrites A (a new batch), HANDOFF; B stays read-only | `m`, `n`, `k`, `elem_bytes` (4 or 8), `tile_m/n/k`, `iterations` |
| `llm_decode` (weight streaming plus KV append) | Init: CPU writes weights, HANDOFF; acc writes the KV cache for `prompt_tokens`. Per step t: CPU writes `io_in`, HANDOFF; acc reads `io_in`, streams all weights, reads KV[0..t−1], appends KV[t], writes `io_out`; HANDOFF; CPU reads `io_out` | `weight_bytes`, `kv_bytes_per_token`, `prompt_tokens`, `decode_steps`, `io_bytes` |
| `bulk_shared` (bulk private data, small shared subset) | The agents alternate chunks. Each streams read-modify-writes over its private array; every `shared_every` private accesses it does a read and write on a **seeded-random** one of the `shared_lines`. If another agent wrote that line last, a single-line HANDOFF from that agent comes first (lock-style; trace v1 forbids HANDOFF X→X) | `private_bytes`, `interleave_lines`, `shared_lines`, `shared_every`, `chunk_ops`, `passes` |

What the seed controls:
- In every pattern it picks write values.
- In `bulk_shared` it also picks which shared line each shared access targets.

The other three patterns therefore have seed-independent addresses and
counters. `bulk_shared` doesn't, which fits the proposal's "small/irregular
shared data".

Simplifications, which the manifests and docs will state:
- GEMM values are random, not products.
- GEMM uses one write per C element, so accumulation happens in registers.
- `llm_decode` has no layers or attention math, and the KV cache stays private
  to the accelerator.
- All patterns are globally serialized, like every v1 trace.

`bulk_shared.interleave_lines` is the granularity knob:
- `0` places each agent's private array on its own pages.
- `k > 0` alternates k-line blocks between the agents.

With region size R lines and k < R, every region holds both agents' private
lines. That is the "same-region/different-line" case
[metrics](../metrics.md#comparison-discipline) asks for. It should cause
false invalidations in region mode and splits in dual mode, and nothing extra in
line mode.

Presets for each pattern:
- `tiny`: fits `configs/oct19-handoff.yml` (64 KiB memory, 8 cache lines per
  agent), with a few hundred records for later RTL runs.
- `small`: needs a new `configs/workloads-small.yml` (1 MiB memory, 64 cache
  lines per agent, L = 128, E = 32). These are bring-up sizes, not an
  equal-budget comparison.

## Stages

**A — common library and CLI.** `dgtrace.py`, `generate.py`, and
`workloads/generators/test_generators.py`. Tests:
- the same seed and inputs give identical bytes; a different seed changes
  write values, and changes addresses only where the seed controls them
  (`bulk_shared`)
- the writer rejects bad alignment, size, line crossing, and out-of-memory
  records
- each checker rule has a negative test: a dropped HANDOFF, a write without
  synchronization, and a HANDOFF covering the consumer's unpublished line
- the manifest's fields and hashes match the file
- existing run directories are never overwritten

**B — `handoff` and `bulk_shared`.**
- Add the `tiny` and `small` presets and the `workloads-small.yml` config.
- A test replays every preset through `model_runner` in line mode, with
  expected READ values emitted, and requires exit 0.
- A golden trace SHA-256 for each `tiny` preset catches unintended output
  changes; the expected change is a `generator_version` bump.
- Hand-derive line counters for `handoff-tiny` with one iteration and check
  them, as was done for the fixture.

**C — `gemm` and `llm_decode`.** Same test treatment as B. Add a test that the
record counts match closed-form counts from the parameters, e.g. GEMM reads =
iterations × (m/tile_m)(n/tile_n)(k/tile_k)(tile_m·tile_k + tile_k·tile_n).

**D — wiring and docs.**
- `run_model.py --trace-manifest` copies the manifest into result provenance in
  place of `trace_generator: unspecified`, after checking that the trace
  SHA-256 matches.
- Make targets:
  - `workload-gen PATTERN= PRESET= SEED=`
  - `workload-run`, which runs gen then `model-run`
  - `workload-test`, added to `make model-test` or kept separate (see question 6)
- Update `make help`, `README.md`, and the workloads READMEs. Document the
  manifest field in `docs/metrics.md`.

Each stage ends with: its unit tests, `make model-test`, `make check`, an
independent read-only review with mutation checks (for example, delete one
HANDOFF emission and confirm a test fails), TASKS.md logging, and a stop for
review.

## Questions for Elliot

1. Expected READ values: emit them (recommended; costs nothing and cross-checks
   the generator against the model scoreboard), or always `-`?
2. Accept checker rules 1–2 above, including that writes also need
   synchronization? This is stricter than the trace-format sentence, and it
   follows the proposed software handoff rule.
3. Presets in `workloads/generators/presets/` (recommended) or under `configs/`?
4. Are the pattern simplifications in the table acceptable for the report?
5. Is the `small` config geometry (1 MiB, 64 lines per agent, L = 128, E = 32)
   OK? Staging it needs your approval, since it is under `configs/`.
6. Should `workload-test` join `make model-test` (slower, but one regression)?
7. Review cadence: two gates (A+B, then C+D) instead of four, so `handoff` and
   `bulk_shared` are usable by Monday 11/02?

## As built: gate 1 deviations

- **CLI and directory names.** The CLI is
  `generate.py --preset FILE.yml --config RUN.yml --seed N --out-root DIR`;
  the preset names its pattern. Run directories are
  `<preset>-s<seed>-<UTC>-<rand>`, mode 0755. The Make variables are
  `WORKLOAD_PRESET/CONFIG/SEED/ROOT`, because `SEED` is already the VCS sim
  seed.
- **Stream seeding.** PRNG streams start at `mix64(index << 32 | seed)`. The
  first version used `seed ^ index * GOLDEN`, which made the shared-line
  stream a one-draw shift of the value stream for seed 0 and 2^14 other
  seeds. Both patterns are at VERSION 2. Version 2 also drops the preset file
  name from the trace comments; it stays in the manifest.
- **Manifest extras.** The manifest also records the PyYAML version and the
  buffer layout. The Git dirty flag (`generators_modified`) covers only
  `workloads/generators/`.
- **Replay coverage.** `make model-test` replays only the tiny presets. The
  small ones take about 92 s and 234 s because of the model's
  per-record full-memory comparison, so they run only with
  `make workload-test WORKLOAD_SLOW=1`.
- **Hand-derived counters.** These use one iteration with 1-line buffers,
  not `handoff-tiny` itself.
- **Mixed-width test.** A hand-built trace of 1-, 2-, 4- and 8-byte accesses
  replays through the model, because every preset uses 8-byte accesses.
- **Config leniency.** PyYAML accepts configs that the flat C++ parser
  rejects (hex, `_`, duplicate keys, inline comments). The C++ parser is
  authoritative at replay; this is documented, not fixed.

## As built: gate 2 deviations

- **GEMM write order.** The CPU writes B once, before the first iteration,
  and publishes it once. A is rewritten and republished every iteration.
- **GEMM counts.** HANDOFF count is 2 × iterations + 1. CPU writes are
  k·n + iterations·m·k. The test checks all three op counts in closed
  form, plus the order of the first tile loads.
- **`llm_decode` buffers.** `weight_bytes`, `kv_bytes_per_token` and
  `io_bytes` must be multiples of `line_bytes`, so handoffs and KV entries
  stay line-aligned.
- **Run directories.** Generator run directories stay mode 0700, matching
  `run_model.py` (its tests assert 0700). This reverses gate 1's 0755.
  `runs/` is in the author's home and ignored by Git.
- **Manifest checks in `run_model.py`.** `--trace-manifest` requires:
  - every manifest field, with the right type;
  - integer schema 1 and `synthetic: true`;
  - a matching trace SHA-256;
  - matching `line_bytes` and `agent_count`;
  - `record_counts` equal to the replay's operation counts.

  Mode and capacities may differ. The manifest is checked only after every
  input is captured, so a failure keeps them all.
- **Review fixes.**
  - Full expected-sequence tests now cover a non-square GEMM (m, n, k and
    the three tile sizes all differ) and the whole `llm_decode-tiny` trace.
    Before, wrong strides or bounds could produce byte-identical traces, and
    KV positions were checked only by the golden hash.
  - `gemm-small` is now non-square: 64×32×48.
- **Make wiring.** `make model-run` gains `MODEL_TRACE_MANIFEST`; `make
  workload-run` generates and replays in one step.

## Not in this plan

- Sweep files and equal-budget capacity rules (11/30).
- Region, dual, and software replay.
- Negative software traces with omitted maintenance (they need accepted
  software rules).
- Random protocol stress tests.
- Concurrency and dependency fields (they need a new trace version).
