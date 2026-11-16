# C++17 Line-Only Reference Model Implementation Plan

Approved by Elliot on 2026-10-25. Spec: the original prompt (since deleted),
[protocol](../protocol.md), [configuration](../configuration.md), and
[trace format](../trace-format.md). The chat plan is recorded here for
resumption. Progress and exact command outcomes belong in [TASKS](../tasks.md).

## Goal and constraints

Implement the line-only reference model in four stages, **stopping for Elliot's
review after every stage**. Stage 3 makes `make model-test` replay the existing
producer/consumer fixture with byte-level checking and the hand-derived counters.
Region/dual/software execution, DPI-C integration, and RTL are outside this work.

- C++17, system g++ 8.5, GNU Make, no external C++ dependencies/test framework.
- One hand-written configuration parser and one trace parser, reused by the
  eventual DPI adapter. Validate complete inputs before execution.
- Globally serialized atomic operations, memory-mediated dirty transfers,
  full-line grants (including upgrades), no implicit EOF drain.
- All artifacts under ignored `build/` and `runs/`; Python only through `.venv`.
- Never commit or push. Do not stage Markdown or configuration files. Preserve
  existing work and report staged state at handoff.
- Update TASKS.md at meaningful checkpoints, including failures/skipped checks,
  current stage, decisions, and the next action; do not rely on chat memory.

## Layout and interfaces

Public headers in `model/include/dgc/`; implementation in `model/src/`; simple
C++ tests in `model/tests/`; Make rules in `model/model.mk`. Components: types,
configuration/trace parsing, line model, metrics, scoreboard, and CLI. A thin
Python wrapper in `scripts/` captures provenance; it does not parse trace or
configuration semantics.

```cpp
Config parse_config(std::istream&);
std::vector<TraceRecord> parse_trace(std::istream&, const Config&);

class LineModel {
public:
    explicit LineModel(const Config&);
    void reset();
    StepResult apply(const TraceRecord&);
    ModelSnapshot snapshot() const;
};
```

TraceRecord contains sequence, agent, operation, address, size, optional value,
and optional peer. Use 64-bit address/range arithmetic (the exclusive endpoint
2^32 is legal). StepResult contains completed sequence, read bytes, and typed
logical events. Snapshot exposes stable caches/directory/backing memory and
replacement pointers for verification. Sparse memory is zero by default;
payload sizes follow configuration.

The core has no parsing, serialization, counter accumulation, or simulated
clock. `apply` completes releases, writebacks, grant installation, and the
original access. Invalid programmatic inputs fail before mutation; internal
errors abort the run (no rollback), and reuse requires cold reset. Schema
parsing recognizes all four modes; execution rejects modes other than line.

## Stage 1: parsers and rejection tests

- [x] Typed configuration/record interfaces and exactly one parser per format.
- [x] Validate all required fields, geometry, numeric bounds and strict lexical
  grammar; errors carry source line and field/sequence context where available.
- [x] Cover fixture, comments, LF/CRLF, empty trace, legal numeric forms,
  unknown/missing/duplicate keys, forbidden YAML syntax, invalid geometry,
  overflow, trace headers/fields/order, alignment/sizes/value bounds, and handoffs.
- [x] A malformed late record rejects the whole trace; no partial replay API.
- [x] `make model-build` and `make model-test`, dependency tracking, no simulator
  or license dependency. Update Make help/README and component documentation.
- [x] Run relevant parser tests, full current model suite, and `make check`.
- [x] Stop for review before the core. Stage 1 passes 195 checks; see TASKS.md
  for commands, review fix, and unavailable sanitizer runtime. Elliot approved
  continuing to stage 2 on 2026-10-25.

## Stage 2: atomic line-mode core

- [x] Implement private MSI caches, line directory, zero-default memory.
- [x] Reads hit S/M, writes hit M; misses/upgrades get a full line; partial stores
  preserve all other bytes. Dirty owners write back before grants.
- [x] Cache release before allocation; inclusive directory replacement preserves
  dirty data and invalidates holders before slot reuse.
- [x] Specified cyclic invalid-slot scan and round-robin pointer behavior.
- [x] HANDOFF is a validated no-op. IDs are requester-local and consumed only by
  GetS/GetM/PutS/PutM; test overflow through the allocator helper.
- [x] Emit events with agent/line/context/cause; no channel simulation.
- [x] Basic transition tests and stable invariants: ownership exclusion,
  directory coverage, shared data clean/equal to memory, unique dirty authority.
- [x] Explain transitions using fixture sequences; stop for review. Core tests
  pass 112 checks, alongside all 195 parser checks. Independent code review found
  no critical/important issues. See TASKS.md for evidence and deferred checks.

## Stage 3: replay, scoreboard, counters, results

Elliot approved continuing on 2026-10-26. Implemented that day following the
[detailed remaining handoff](2026-10-26-line-model-remaining.md); independent
review findings fixed. See TASKS.md for evidence. Awaiting Elliot's review.

- [x] Independent byte scoreboard derives expected bytes only from completed
  trace stores. Check every actual read, plus explicit fixture expectations.
- [x] After every record, compare architectural memory (backing memory overlaid
  by dirty cache bytes) against scoreboard; include all model-resident and
  scoreboard-touched locations so accidental extra writes are detected.
- [x] Separate event collector implements only diagnostic metrics:
  read_ops/write_ops/handoff_ops, cache_read_hits/cache_write_hits,
  cache_data_misses/cache_permission_misses, directory_demand_lookups/
  directory_release_lookups, memory_line_reads/memory_line_writes,
  invalidated_lines and dirty_writeback_lines by cause, downgraded_lines.
  Causes: coherence, cache_replacement, directory_replacement.
- [x] Fixture assertions: operations 3/2/2, demand/release 4/0, memory reads/writes
  4/2, read/write hits 1/0, data/permission misses 3/1, coherence invalidations 1,
  downgrades 2, coherence dirty writebacks 2. "2 writes" means memory writes.
- [x] Add `make model-run`: versioned JSON success result with backend=model,
  mode=line, measurement_scope=line_diagnostics_v1, config and integer counters.
- [x] Wrapper captures exact input bytes before launch and supplies private
  copies; record SHA-256, original paths, invocation, seed, compiler/build identity,
  build-time source fingerprint and binary hash. Include wrapper/Make inputs.
- [x] Errors return nonzero with context and no successful result; EOF never
  drains caches. Omit latency fields. Defer message bytes, physical tag searches,
  occupancy/storage and other-mode counters.
- [x] Stop for review with fixture results and inspectable JSON
  (`runs/model/20261026T081234Z-os3dlmkc/result.json`).

## Stage 4: directed regression

- [ ] Zero-filled misses, hits, sharing/upgrades, competing writers, all access
  sizes, partial writes, independent lines within one region.
- [ ] Clean/dirty cache eviction and inclusive directory replacement.
- [ ] Invalid-slot scanning, wrap, no pointer advance on hits/upgrades/probes.
- [ ] Reset/abort restart, ID exhaustion, expected-value mismatch, dirty EOF.
  Cold restart resets model, counters, and scoreboard together.
- [ ] Run smallest affected tests, full model regression and docs check; document
  limitations and stop for review.

## Decisions and baseline

The diagnostic metric subset and result envelope above are approved; the rest
of metrics.md remains proposed. Check architectural data after every operation,
not raw backing memory alone. The fixture's S-to-M upgrade legitimately incurs
a fourth memory read under the accepted project simplification.

Planning baseline: `make check` passed (36 documents, 88 links); `g++ --version`
reported 8.5.0. No model tests existed. Plan mode prevented filesystem writes
during planning; this file and TASKS are written before implementation.
