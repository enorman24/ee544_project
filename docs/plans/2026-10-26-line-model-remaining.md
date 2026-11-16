# Line model: detailed remaining implementation handoff

Status: **stage 3 implemented and independently reviewed 2026-10-26**; see
[TASKS.md](../tasks.md) for files, commands, and the review fixes. Stage 4
waits for Elliot's stage-3 review; do not start it without approval. The stage-3
sections below remain the specification the implementation followed.

This refines the [approved four-stage plan](2026-10-25-line-model.md).
[TASKS.md](../tasks.md) is the progress/command ledger. Accepted behavior
is in the protocol, trace, configuration, and selected metrics contracts under
`docs/`. This document's implementation details are engineering defaults for
the already-approved scope, not additional accepted protocol behavior.

## Resume instructions and current state

1. Read AGENTS.md, TASKS.md, this handoff, and the original plan.
2. Inspect the actual files and run `make model-test` before changing anything.
   Last verified: 195 parser checks and 112 core checks, g++ 8.5.0; no warnings.
3. Preserve existing unstaged/untracked work. The current branch is `elliot/dev`.
   No files are staged. Most contracts and all new model sources are untracked;
   a Git commit hash alone does not capture this work. Never commit or push.
   Do not stage Markdown/configuration files. Do not clean away untracked files.
4. Implement the stage-3 tasks below using tests first and update TASKS after
   meaningful steps, including failures and exact verification commands.
5. Stop for Elliot's stage-3 review. Do not begin stage 4 automatically.

Existing implementation:

- `model/include/dgc/config.hpp`, `trace.hpp`: typed inputs, one parser each,
  reusable validation. Whole trace is validated before return.
- `line_model.hpp`: `LineModel(Config)`, `apply(TraceRecord)`, `reset()`,
  `snapshot()`; StepResult has seq/agent/op, address-order read bytes, logical
  events. Snapshot has caches, directory, sparse backing memory, pointers, IDs,
  and next sequence. Snapshots are copies.
- `model/src/line_model.cc`: atomic MSI operations, memory-mediated dirty
  transfer, full-line upgrade grants, cache release and inclusive replacement.
- `line_invariants.cc`: independent stable-state checks, called after apply.
  This checks coherence metadata/data authority, **not** architectural history.
- `transaction_id.hpp`: checked private allocator, tested directly at exhaustion.
- `model/model.mk`: parser/core tests and Make targets. Currently a wildcard
  treats every `model/src/*.cc` as a library source; exclude the new CLI main.
- `.venv/bin/python` is Python 3.12.15. Use it with `PYTHONPATH` cleared.
- UBSan cannot link: `/usr/lib64/libubsan.so.1.0.0` is missing. Do not repeat
  the attempt unless the environment changes. RTL/DPI have not been implemented.

Core semantics the runner must respect:

- Records start at seq 0 and complete one at a time. `InputError` occurs before
  mutation; the runner must nevertheless terminate the invalid run.
- `ModelError` poisons the model until cold reset. There is no rollback.
- Expected READ values are deliberately not checked by the core.
- HANDOFF returns no protocol events in line mode but is a completed operation.
- EOF must not write back dirty caches. Compare architectural memory using dirty
  cache bytes over backing memory. A stale backing-memory byte is not a failure.
- No model timing fields. No forwarding, concurrency, extra modes, or DPI yet.

## Stage 3A — independent byte scoreboard

Create `model/include/dgc/scoreboard.hpp`, `model/src/scoreboard.cc`, and begin
`model/tests/replay_test.cc` with the existing small exception-based test style.

Public interface:

```cpp
class ByteScoreboard {
public:
    explicit ByteScoreboard(const Config&);
    void reset();
    void observe(const TraceRecord&, const StepResult&, const ModelSnapshot&);
};
```

Own a copy of validated Config, a next-sequence value, and a sparse map from
byte address to expected byte. Default bytes are zero; entries for stored zeroes
may be omitted. Expectations must come **only from trace writes**, never from
model snapshots, returned read data, or a core data accessor.

For each completed record:

1. Validate record/result seq, agent, and op agreement, expected sequence, and
   read-byte length (size for READ, empty otherwise). Check snapshot.next_seq is
   record.seq + 1 using 64-bit arithmetic. Check snapshot invariants.
2. READ: compare every returned byte to the scoreboard. If a literal expected
   value is present, separately compare its little-endian bytes too.
3. WRITE: update just its size bytes from the trace value, little-endian.
4. HANDOFF: leave expected data unchanged.
5. Compare architectural memory after **every** record, including stores and
   handoffs. Collect line bases from backing memory, all valid cache lines, and
   scoreboard addresses. For each byte in that union, select a dirty cache byte
   if present, otherwise backing memory or zero; compare with expected history.
   This detects lost writes and unintended writes outside the requested bytes.
   Do not scan all configured memory or allocate a 4 GiB byte array.
6. Advance scoreboard sequence only on success. On mismatch throw ModelError
   with seq, byte address, expected/actual byte and check type. The run aborts;
   scoreboard state need not roll back, but must be reset before reuse.

Tests before implementation:

- Zero reads with `value: -`; completed partial stores and later reads.
- Correct dirty data over stale backing memory passes; corrupt dirty data fails.
- Wrong read bytes fail even with no READ expectation. Correct history with an
  incorrect explicit expectation also fails.
- Corrupt a byte outside the store footprint in a snapshot: failure immediately,
  even when the trace never reads that byte.
- Lost expected data absent from both memory and cache fails; all-zero untouched
  lines pass. Corruption in a remote memory-only line fails.
- Mismatched completion metadata and wrong read-byte length fail.
- Reset clears expected bytes and sequence. Do not add model mutation hooks:
  corruption tests edit returned snapshot/result copies before observing them.

## Stage 3B — diagnostics and complete replay

Create public `metrics.hpp` and `replay.hpp`, sources `metrics.cc`, `replay.cc`.

Interfaces:

```cpp
struct CauseCounts {
    std::uint64_t coherence{}, cache_replacement{}, directory_replacement{};
};
struct Counters; // Exact fields below, all uint64_t except CauseCounts fields.
class Metrics {
public:
    void reset();
    void observe(const StepResult&);
    const Counters& counters() const;
};
struct ReplayResult {
    Counters counters;
    std::uint64_t completed_records{};
    ModelSnapshot final_state;
};
ReplayResult replay(const Config&, const std::vector<TraceRecord>&);
```

Counters and their sole increment source:

| Field | Increment |
| --- | --- |
| read_ops / write_ops / handoff_ops | Completed result's Op |
| cache_read_hits / cache_write_hits | ReadHit / WriteHit event |
| cache_data_misses / cache_permission_misses | DataMiss / PermissionMiss |
| directory_demand_lookups | GetS or GetM |
| directory_release_lookups | PutS or PutM |
| memory_line_reads / memory_line_writes | MemRead / MemWrite |
| downgraded_lines | Downgrade |
| invalidated_lines: CauseCounts | Invalidate, by event cause |
| dirty_writeback_lines: CauseCounts | DirtyWriteback, by event cause |

Do not count MemData/MemAck as extra memory operations, or ProbeData/PutM as
extra dirty-writeback lines. Local cache release invalidations belong to
cache_replacement; inclusive victim probes to directory_replacement. Do not
emit unimplemented metric names with invented zeroes. Preserve integer counts.

`replay` first validates Config, supported mode, and the entire vector's record
semantics/sequences before constructing/executing the model. This keeps typed
callers as safe as parser callers. Construct a fresh core, scoreboard, and
collector for every replay. For each record: apply, obtain snapshot, scoreboard
observe, then metrics observe. Only return after all records succeed. Final
snapshot is for tests/future checking; it is not a memory dump in the JSON.

Tests:

- Parse the real config/fixture using existing parsers and replay all 7 records.
  Assert reads/writes/handoffs=3/2/2; demand/release=4/0; memory reads/writes=4/2;
  read/write hits=1/0; data/permission misses=3/1; coherence invalidations=1;
  downgrades=2; coherence dirty writebacks=2; all replacement cause counts=0.
- Small cache/directory configurations force each replacement cause. Confirm
  dirty returns counted once and downgrades do not count as invalidations.
- Empty trace succeeds with all zero counters and cold state.
- A store-only trace finishes with dirty cache data and zero memory writes.
- Malformed late typed record and explicit expectation mismatch throw and
  produce no ReplayResult. Two separate replay calls start from cold state.

## Stage 3C — C++ CLI and JSON

Create `result.hpp`/`result.cc` for
`void write_result_json(std::ostream&, const Config&, const ReplayResult&)`.
Create `model/src/main.cc` with required `--config PATH --trace PATH` arguments;
reject missing/duplicate/unknown arguments. Open both files, parse the complete
inputs, replay, then serialize exactly one success JSON object to stdout.
No stdout success data before replay completes. Diagnostics go to stderr and
exit nonzero, with filenames plus existing line/seq context. Check output errors.

Raw C++ JSON fields:

```text
schema_version: 1
status: "success"
backend: "model"
mode: "line"
measurement_scope: "line_diagnostics_v1"
completed_records: integer
configuration: all 14 effective configuration fields
counters: exactly the diagnostic fields above, nested cause objects
```

All emitted strings here are known fixed words or validated configuration words;
no paths or arbitrary error messages belong in this writer. Python later adds
provenance. Never emit cycle/latency estimates or label raw backing memory final
architectural memory. A direct CLI result lacks provenance; use `make model-run`
for saved experiment artifacts.

## Stage 3D — build identity, provenance wrapper, Make integration

Use Python standard library only. Create `scripts/model_build_info.py`,
`scripts/run_model.py`, and `scripts/test_model_runner.py` (unittest/subprocess).
No second configuration/trace parser, YAML reader, or homemade SHA implementation.

Build identity design:

- Before compiling, generate `build/model/build-inputs.json` from a deterministic
  sorted list of actual model sources/headers, relevant tests, Makefile,
  model/model.mk, mk/env.mk, mk/local.mk if present, runner/build scripts, and
  the protocol/configuration/trace/metrics/decision-0002 contracts.
- Hash relative paths plus exact bytes, record per-file SHA-256 and aggregate
  SHA-256, compiler command/version and effective compile/link flags, source
  revision if available. Include untracked files in the explicit input set.
- Run the preparation check each Make invocation but rewrite the stamp only
  when content changes. Objects depend on it, so changed flags/tool identity or
  inputs cannot leave stale objects described by a new manifest.
- After linking `model_runner`, confirm input hashes still match; if they changed
  during the build, fail and require rebuild. Atomically write
  `model_runner.build.json` with build identity plus the binary SHA-256.
- Use the repository `.venv` Make prerequisite for these Python steps. Update
  old README claims that model builds need no Python: provenance now uses it,
  but builds/runs still require no simulator/license or new dependencies.

Wrapper behavior:

- CLI takes binary, build-info, config, trace, and output-root paths. Make supplies
  defaults: build/model/model_runner, accompanying build manifest, existing
  fixture/config, and runs/model. Allow MODEL_BUILD_DIR overrides consistently.
- Create a unique private directory beneath output root. Never reuse/overwrite
  an old successful result. Read exact config/trace bytes once; save captured
  copies in the new directory and compute SHA-256 from those same bytes.
- Capture the binary and build manifest; verify binary hash matches its build
  identity. Execute the captured binary against captured inputs (not mutable
  original paths) with subprocess argv, never shell=True.
- Preserve stdout/stderr logs and provenance for failed runs. On nonzero exit,
  invalid/incomplete result JSON, hash mismatch, or I/O failure, return nonzero
  and leave no `result.json`. A failure.json may record failure and context.
- On success, add provenance: original paths, captured file hashes, binary hash,
  build identity, invocation, Python/compiler versions, config seed, UTC run
  timestamp. For externally supplied traces, record generator as unspecified
  rather than inventing one. The config seed is not proof of trace generation.
- Write result.json via temporary file + atomic rename only after all checks.
  Print its path on success; diagnostics on stderr. Record format/version in
  metrics.md and the model README. Failure logs never masquerade as plot inputs.

Make changes:

- Replace source wildcard with explicit library sources or filter out main.cc.
  Link parser/core/replay test binaries separately from model_runner.
- `make model-build`: build these binaries and runner build identity.
- `make model-test`: existing suites, replay suite, and Python CLI/provenance
  integration tests. Existing narrow filters remain documented.
- `make model-run MODEL_CONFIG=... MODEL_TRACE=...`: default existing fixture,
  invoke wrapper and report the saved result path. Add Make help/README entries.
- Keep all compiler flags model-local; do not alter VCS flags or launch GUIs.

Python integration tests must inspect actual artifacts/process results:

- Successful fixture JSON has exact counters, complete config, scope/backend,
  and hashes of captured bytes; no latency fields.
- LF vs CRLF/comment edits change trace hashes even with identical semantics.
- Paths containing spaces/quotes work; subprocess argument boundaries hold.
- Bad late trace, unsupported mode, wrong expected value, missing files,
  tampered binary/manifest, or unsuccessful subprocess produce no result.json.
- Repeated runs get distinct directories; failure cannot overwrite a prior
  success. Captured inputs remain available for failed-run reproduction.
- Build fingerprint changes for edited untracked source/header or compile flags;
  unchanged build inputs do not force recompilation. Use isolated temporary
  test inputs/build directories; do not alter real user source for a test.

Stage-3 acceptance commands: smallest new test first, then `make model-test`,
`make model-run`, `make check`, `git diff --check`, and
`git diff --cached --name-only`. Inspect the saved fixture result and record its
path and counter values in TASKS. Run the standalone regression with
`VCS_HOME=/nonexistent VERDI_HOME=/nonexistent` when build changes are complete.
Request one independent code review; fix important findings with regression
tests. Stop for Elliot's review. No RTL simulation claims.

## Stage 4 — broader directed regression (after stage-3 review)

Extend existing tests rather than creating a second simulator or parser.

1. All read/write widths 1/2/4/8, mixed partial stores, first/last legal memory
   addresses and line edges; compare untouched bytes against independent history.
2. Private S/M hits, shared reads, S-to-M upgrades, dirty owner read/write
   transfer, zero-valued stores, and independent lines in one region.
3. Cache capacity 1 and small multi-slot caches: dirty/clean eviction; shared
   clean release retains other sharers; last release frees directory entry.
4. Directory capacity 1 and small multi-slot tables: invalidate all holders,
   dirty data survives replacement/reaccess; requester victim cases; events
   carry correct replacement cause, victim address, and triggering key.
5. Round-robin pointer wrap and invalid holes not at current pointer; scans use
   the first cyclic invalid slot. Hits, upgrades, and probes never advance it.
6. Dirty EOF has no implicit drain. Empty runs and two cold replay calls are
   independent. Explicit expected-value mismatch reports seq/address.
7. Extend ID tests around final valid ID/exhaustion; hits/HANDOFF/probe responses
   consume no requester IDs. Replacement can consume release + demand IDs.
8. End-to-end poisoned-core test without production setters: in an isolated test
   binary, a test-only one-shot allocation failure can fail an event allocation
   during apply. Disable failure automatically after the one throw so reporting
   can allocate. Assert ModelError, apply/snapshot rejection until reset, then
   cold zero data and reset IDs. Do not modify global allocation in other tests.
9. For operation sequences involving probes/releases, verify each logical
   request has exactly its required completion and every probe target completes
   before dependent grant. This checks logical ordering, not RTL handshakes.

Do not add random workload infrastructure for this milestone. If a discovered
failure needs a generated reproducer, preserve the seed and minimized trace.
Run each affected group, full regression, docs checks, and independent review.
Update TASKS with exact outcomes and stop for final model-milestone review.

## Beyond this model milestone — genuinely unresolved work

These are **not** decision-complete implementation tasks yet. Do not invent the
missing contracts or imply the whole project has been implemented/planned fully.

- DPI-C/line RTL: Elliot/Joydeep must settle packed message widths, ownership of
  backing memory (RTL vs testbench), configuration-to-parameter mapping, and
  first channel interfaces. Then plan adapter lifecycle/error mapping and replay
  reuse, line directory/private cache FSMs, trace agents, data scoreboard, SVA,
  VCS regression and fixture comparison at completion boundaries.
- Region, dual, software: protocol sections remain proposed. Accept/refine them
  before implementation. Bring up each mode in the shared model before RTL;
  keep line-only RTL verified if later modes use the model-only fallback.
- Workload generators/sweeps/plots: follow proposal's synthetic workload scope;
  define generators, saved seeds, equal-budget capacity rules, provenance and
  actual accepted metrics before claiming comparisons or performance results.
- Forwarding, concurrency, permission-only upgrades: explicitly deferred in
  decision 0002. Concurrency needs new trace/protocol/verification rules and
  author agreement; no transient-state scaffolding belongs in current work.
- Publishing Markdown/configs and full RTL schedule are author decisions.

The next implementer should finish stages 3–4 first, not expand into these items.
