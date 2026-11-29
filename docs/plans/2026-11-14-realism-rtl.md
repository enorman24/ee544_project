# Realism-pass RTL implementation plan

Status: implemented. Written 2026-11-14 for the orchestrator; Phase 2B (stages
1-3) and Phase 3B are built, with `make rtl-test` at 850 cases. Where the build
differs from this plan, [0003](../decisions/0003-line-rtl-interface.md) section
6 and its "As built" notes, and the case counts below, describe what was built.
Elliot reviews it with the implementation.

Rules: [0007](../decisions/0007-realism-pass.md) rows 3–9 and its "RTL"
consequences, the phases in [IMPROVEMENTS.md](../../IMPROVEMENTS.md#phases),
the RTL interface in [0003](../decisions/0003-line-rtl-interface.md), the
[protocol](../protocol.md), [metrics](../metrics.md), and
[configuration](../configuration.md) as Phase 1 and 2A leave them. The model is
the reference; do not change it to fit the RTL. Agents report commands and
outcomes; the orchestrator logs them in [tasks](../tasks.md).

## Goal

Phase 2B: the RTL runs any agent count from 2 to 16 with CPU and accelerator
cache sizes (stage 1, decision 9), set-indexed caches and directory tables with
both replacement policies (stage 2), and the `diagnostics_v4` counters (stage 3).
Phase 3B: direct forwarding and Upgrade. Every stage keeps the 374 existing
`make rtl-test` cases passing with unchanged counters. Silent eviction and
software mode stay model-only: the RTL rejects `clean_eviction: silent` and
`mode: software` at every stage.

## Starting point (from Phases 1 and 2A)

Check each with `git diff` and the specs before stage 1; a missing item blocks
the stage that needs it.

- The 19 config fields are in every config, `cfg_sv`, the DPI adapter and
  `pkg_check`, at the values that reproduce today. `cfg_sv` (and the DPI, if it
  checks separately) rejects: more than 2 agents and differing cache sizes
  (lifted in stage 1); ways ≠ entries in any cache or table and `tree_plru`
  (stage 2); `forward` and `permission` (3B); `silent` and `software` (always).
  Each reject has a negative test in `model/tests/cfg_sv_test.cc`.
- The model runs any agent count, sets, and both policies; its snapshot
  exposes per-agent cache slots and per-set replacement state. 2A adds
  forwarding and Upgrade, which only 3B needs. The model counts
  `diagnostics_v4`, so Phase 1's unchanged 374-case check already needs the
  DPI to compare and write v3 counters only (a v3 name list and a v3-scope
  result); stage 3 removes that.
- Generators write N-agent traces when given a config with `agent_count` > 2.
- Hand-counted directed traces, with derivations in
  [workloads/tests/README.md](../../workloads/tests/README.md): 3 sharers
  invalidated in agent-ID order; a 2-way conflict eviction under each policy;
  forwarded GetM and GetS; an Upgrade (each in the modes where it applies).
  If one is missing when its stage starts, that stage writes it, hand count
  first (agent rules).
- 2A edits `model/` while stages 1–3 run, and 3A runs the model beside 3B.
  `make sim` compiles `model/src` straight into each simulation
  (`tb/sim/vcs.mk`), so simulate only while the model builds and
  `make model-test` passes. Set `MODEL_BUILD_DIR`, `MODEL_RUN_ROOT` and
  `WORKLOAD_ROOT` under the scratchpad for every model `make` call.

**Read from the model as built, not decided here.** These are interfaces the
RTL must match exactly; confirm each in `coherence_model.cc`, `metrics.cc` and
the specs before the stage that needs it, and stop if the spec is silent:
slot numbering under sets (expected `set × ways + way`); the layout of per-set
pointers and tree bits in the snapshot; which lookups touch an entry (a dual
demand's region lookup when a line entry wins or a split follows, a victim
slot reused after probes); the cause of each
message; and the v4 counter names.

## What the current RTL already does

- The directory sends demand probes to `lowest(probe_todo)`, one at a time,
  so several sharers are already probed in agent-ID order, after a replaced
  entry's holders. Stage 1 needs no directory FSM change; its work is the
  package, the top, per-instance cache sizes, the testbench, SVA, and tests.
- Every protocol message except 3B's FwdData crosses a directory port, so
  message counts can be taken there.
- `dgc_finish` writes the **model's** counters into the RTL result after
  checking that the RTL's equal them. An RTL result may therefore name only
  counters the RTL counted.
- At any A from 2 to 16 the metrics header is 74–80 bits, so 10 bytes. Check
  this against `metrics.md` as Phase 1 writes it.

## Stage 1: generated `AGENTS`, 2–16 agents (row 3)

Files: `rtl/common/dgc_pkg.sv`, `dgc_line_top.sv`, `dgc_line_counters.sv`
(review only), `rtl/cache/dgc_line_cache.sv`; `model/tools/cfg_sv.cc` and its
test; `tb/dpi/dgc_dpi.cc`, `dgc_dpi_test.cc`; `tb/sim/line_trace/line_trace_tb.sv`,
`tb/sim/dpi_check/dpi_check_tb.sv`, `tb/sim/pkg_check/pkg_check_tb.sv`;
`tb/assertions/dgc_line_dir_sva.sv`; `scripts/rtl_test.py`; new configs;
0003 and the READMEs for the DPI, assertions, simulation and configs.

Steps:
1. Before any edit, run `make rtl-test` once and save every case's per-record
   cycle lines (`matches the model (N cycles)` in `runs/rtl-test/*/sim.log`)
   to the scratchpad as the cycle baseline.
2. `cfg_sv` emits `CFG_AGENT_COUNT`, `CFG_CPU_AGENTS`, `CFG_CPU_CACHE_LINES`
   and `CFG_ACCEL_CACHE_LINES` (if Phase 1 did not). Lift the two rejects;
   turn their negative tests into expected-output tests.
3. `dgc_pkg`: `AGENTS = int'(CFG_AGENT_COUNT)`, as `READ_GRANT_EXCLUSIVE` is
   read; a constant function `cache_lines_of(agent)` (CPU size below
   `CFG_CPU_AGENTS`, else accelerator size). `dgc_line_top`: pass
   `.NumSlots(cache_lines_of(a))` to each cache; extend the elaboration check
   to both cache sizes and to AGENTS outside 2..16 (the DPI passes masks as a
   32-bit `unsigned int`).
4. Cache: `NumSlots` becomes a module parameter (UpperCamelCase, per the style
   guide) instead of the config constant. Nothing else changes.
5. DPI: per-agent slot vectors sized by role; agent, owner and mask range
   checks against the configured count. Fake-RTL replay in `dgc_dpi_test.cc`
   at 4 agents with different CPU and accelerator sizes, plus a negative test
   for a slot beyond that agent's size.
6. Testbench: per-agent `localparam` slot count in each `g_report` block;
   watchdog K from the larger cache size (P = 2·AGENTS already scales); a
   `$fatal` if a record's agent is not below AGENTS; `expect_field` for every
   new field. `dpi_check`: per-agent slot counts.
7. `pkg_check`: replace the 1-bit agent field in the hand-summed struct widths
   with a hand table of AGENT_W (1 for A = 2, 2 for 3–4, 3 for 5–8, 4 for
   9–16) and check `AGENTS` against `CFG_AGENT_COUNT`.
8. SVA: demand probes to strictly increasing agent IDs within one probe group
   (same transaction, same replacement flag, same base). Update the coverage
   note in `tb/assertions/README.md`: at A = 4 a demand probes three caches.
9. `rtl_test.py`: the cases below. Keep every existing case name; new names
   start `agents4/`, `agents3/` or `agents16/`.

Configs needed. 0007 gives the new small configs to the model work, so reuse
Phase 1's where one has the property; otherwise add these (Elliot approves
staging `configs/`):

| Config | Based on | Changes |
| --- | --- | --- |
| `configs/line-a4.yml`, `region-a4.yml`, `dual-a4.yml` | `default.yml`, `region-default.yml`, `dual-default.yml` | `agent_count: 4`, `cpu_agents: 2`, accelerator caches twice the CPU size (16) |
| `configs/line-evict-a4.yml`, `region-evict-a4.yml`, `dual-small-l-a4.yml` | `line-evict.yml`, `region-evict.yml`, `dual-small-l.yml` | `agent_count: 4`, `cpu_agents: 2`, accelerator caches twice the CPU size (4, 4, 16) |
| `tb/sim/pkg_check/agents16.yml` | `wide.yml` | `agent_count: 16`, distinct `cpu_agents` |

Twins (decision 1) are generated by `rtl_test.py` into `build/rtl-test/configs/`:
the same config with only `agent_count` changed. With `cpu_agents: 1` and both
sizes equal, idle agents hold nothing and are never probed, so a 2-agent trace
must give exactly its 2-agent hand counts.

| New cases | Count |
| --- | ---: |
| Every hand-counted directed pair (3 line, 17 region, 12 dual, 14 exclusive) on its A = 4 twin, seed 1; the 26 with tuples check them | 46 |
| The 3-sharer trace on the 4-agent configs it was hand-counted on, seeds 1–3, with its README hand counts (assumes one config per mode) | 9 |
| `handoff-tiny`, `bulk_shared-tiny`, `read_shared-tiny`, generated with `line-a4.yml`, on the three `*-a4` configs, seeds 1–3 | 27 |
| `random-tiny`, generated at A = 4, on the three small `*-a4` configs, seeds 1–3 | 9 |
| `producer-consumer-v1` on A = 3 and A = 16 twins of `default.yml`, seed 1; `pkg_check` on `agents16.yml` | 3 |
| **Total** `make rtl-test` | **468** |

Pass (one RTL simulation at a time):
- `make model-cfg-sv-test`, `make model-dpi-test`, `make model-test`.
- `make sv-lint`, `make sv-format-check`.
- `make sim TEST=pkg_check WAVES=0 SIM_CONFIG=tb/sim/pkg_check/agents16.yml`.
- `make sim TEST=line_trace WAVES=0 SEED=1 SIM_CONFIG=<its config> SIM_TRACE=<3-sharer trace>`,
  once per mode.
- Every count builds and runs, once: for n in 2..16, a `default.yml` copy with
  `agent_count: n` under `build/agents/`, then
  `make sim TEST=line_trace WAVES=0 SEED=1 SIM_CONFIG=build/agents/default-a$n.yml`.
- `make rtl-test`: 468/468. The 374 existing cases have counters equal to
  `scratchpad/baseline/rtl-test` and cycle counts equal to step 1's baseline
  (A = 2 changes no timing).
- `make check`.

Resume: inspect `git diff` of the files above; rerun the pass checks in order
and finish what fails. If step 1's cycle baseline is missing and RTL files have
already changed, skip the cycle comparison and say so in the report; the
counter comparison with `scratchpad/baseline/rtl-test` still applies.

Risks:
- `pkg_check`'s hand widths and `dpi_check`'s fixed slot counts assume two
  agents and one cache size; both fail at once if missed.
- A non-power-of-two A (3) leaves agent IDs unused; range checks must use A,
  not `2^AGENT_W`.
- Timing is not measured (synthesis is not in scope). The wider masks add an
  A-bit priority encoder and A-way counter sums; what grows is simulation time,
  which rises with A through the report loops.
- About 24 new configs each need a first VCS build, so the first stage 1
  regression is much slower than later ones.

## Stage 2: sets and replacement (rows 4 and 5)

Files: `rtl/common/dgc_pkg.sv`, `rtl/cache/dgc_line_cache.sv`,
`rtl/directory/dgc_line_dir.sv`; `cfg_sv`; DPI (`dgc_dpi.{hpp,cc}`,
`dgc_dpi_pkg.sv`, `dgc_dpi_test.cc`); `line_trace_tb.sv`, `dpi_check_tb.sv`,
`pkg_check_tb.sv`; SVA; `rtl_test.py`; new configs; 0003 and READMEs.

Steps:
1. `cfg_sv` emits `CFG_CACHE_WAYS`, `CFG_DIRECTORY_LINE_WAYS`,
   `CFG_DIRECTORY_REGION_WAYS` and a `CFG_REPLACEMENT_TREE_PLRU` bit; lift the
   set-associative and `tree_plru` rejects.
2. Geometry per table: ways from its field, sets = entries / ways. The
   region-mode table and dual's region table use `directory_region_ways`.
   Set index = unit number mod sets, written as `%` with a constant divisor
   (line number for caches and the line table, region number for region
   tables). Keep full-address tags: tag shortening (row 10) is analytical only.
3. Per-set replacement state: round-robin pointer `next_way_q[sets]` and tree
   bits `plru_q[sets]` (W − 1 bits). Only the configured policy's state
   changes. Widths need the existing `> 1 ? $clog2 : 1` guard for W = 1 and
   one set.
4. Cache: hit search, free-way search and victim choice within the line's set.
   `round_robin`: first invalid way scanning cyclically from the set's pointer,
   else the pointed-to way; advance past the chosen way. `tree_plru`: first
   invalid way in way order, else follow the bits (0 points to the lower
   half). Touch on a hit (at `op_req` acceptance) and at grant install, never
   on a release, probe or region sibling promotion. Probe scans, `last_line`
   and sibling promotion still scan every slot, because a region's lines fall
   in different sets.
5. Directory: the same per table. Touch on a demand lookup that finds or
   allocates an entry, including a victim slot reused after its probes;
   releases, probes and permission or presence changes touch nothing. A dual
   split allocates in the target line's line-table set.
6. DPI: per-set replacement reports (decision 6) for each cache, the
   directory table and dual's region table, compared with the model snapshot
   after every record; slot numbering as the model's. Fake-RTL replay with
   sets under both policies.
7. SVA: a lookup's slot lies in the indexed set; only the policy's state
   changes; replacement state changes only on a touch or allocation.
8. `pkg_check` on a set-associative config. `rtl_test.py`: the cases below.
9. One manual run with three sets (decision 7).

Configs needed, all with power-of-two sets as row 4 requires for RTL tests;
reuse Phase 1's where one has the property:

| Config | Values |
| --- | --- |
| `configs/{line,region,dual}-sets-rr.yml` | `default.yml` values except caches 8 lines 2-way (4 sets), line table 8 entries 2-way, region table 4 entries 2-way, `round_robin` |
| `configs/{line,region,dual}-sets-plru.yml` | the same with `tree_plru` |
| `configs/{line,region,dual}-sets-a4.yml` | 4 agents, `cpu_agents: 2`, caches 8 (CPU) and 16 (accelerator) lines 4-way, line table 16 entries 4-way, region table 8 entries 4-way, `tree_plru` (two-level trees) |
| `tb/sim/pkg_check/sets.yml` | distinct ways for each table, `tree_plru` |

The conflict traces run on the configs they were hand-counted on.

| New cases | Count |
| --- | ---: |
| The 2-way conflict trace per mode, under each policy, seeds 1–3, with hand counts (assumes one trace per mode) | 18 |
| `random-tiny` and `bulk_shared-tiny` on the six `*-sets-{rr,plru}` configs, seeds 1–3 | 36 |
| `random-tiny` and `read_shared-tiny` generated at A = 4, on the three `*-sets-a4` configs, seeds 1–3 | 18 |
| `pkg_check` on `sets.yml` | 1 |
| **Total planned** `make rtl-test` | **541** |
| As built, added from the stage reviews: `three-sharers-v1` on the three `*-sets-a4` configs (9) and `cache-sizes-v1` on `line-cache-sizes.yml` (3), seeds 1–3; the A = 4 `random-tiny` on `{region,dual}-sets-a4-evict.yml` (2) and `{line,region,dual}-deep-a4.yml` (3), seed 1 | 17 |
| **Total as built** `make rtl-test` | **558** |

Pass: as stage 1, with `make sim TEST=line_trace WAVES=0 SEED=1` on each
conflict trace and its rr and plru configs first, then `make rtl-test` 541/541
(558/558 as built).
The 374 existing cases have one set per table, so their counters and cycle
counts must equal the baseline: keep the set lookup in the same cycle as
today's search.

Resume: as stage 1. Each table is independent, so finish the cache first:
caches set-associative with fully associative tables must pass on
`random-tiny` before starting the directory.

Risks:
- Slot order or tree-bit layout different from the model's fails at the first
  record that fills a set; read both from the model first.
- `round_robin` fills from the set's pointer and `tree_plru` from way 0. No
  one-set test uses `tree_plru`, and one pointer shared by every set passes
  every one-set test, so both mistakes show only with sets.
- Touch points are the likeliest mismatch: hit versus permission miss,
  install versus allocation, and dual's two tables.
- W = 1 or one set gives zero-width types without the guard.
- Lint: module parameters UpperCamelCase, `_d`/`_q` pairs for the new arrays
  (Verible does not check these); `%` with a parameter is fine.

## Stage 3: `diagnostics_v4` counters (row 9)

0007 checks the RTL's new counters against the model but no phase owns them.
Recommendation (decision 4): a third 2B stage, after sets. These messages
exist today, so 3B then adds only its two opcodes and two scalars, and the RTL
checks the model's traffic counting before forwarding changes it.

| Stage | RTL counts | DPI compares each record | RTL result |
| --- | --- | --- | --- |
| 2B.1, 2B.2 | the 28 v3 counters | v3 names only; the completeness check requires only those | `diagnostics_v3` counters with the 19-field configuration (decision 3) |
| 2B.3 | v3, messages by opcode × cause, `empty_probe_targets`; zero for what cannot occur (decision 5) | all of v4; the DPI derives link-class totals and control, payload and logical bytes from the RTL's message counts with the model's byte rule | `diagnostics_v4` |
| 3B | adds FwdData and Upgrade rows, `forwarded_lines`, `permission_only_grants` | all of v4 | `diagnostics_v4` |

Bytes and link totals are therefore derived, not measured separately. Link
class follows from opcode, and each message's bytes from the header formula
and whether it carries data.

Steps:
1. Remove the DPI's v3 name list and v3-scope result writer (see Starting
   point; if Phase 1 left them out, stage 1 adds them first).
2. Message cause: `cause_e` has no cache_replacement value and is only a
   level, and the counters' `default` arms mean coherence (0003 resolved
   question 10 flagged this). Derive each message's cause from the active
   transaction, not once at acceptance: a release's messages are
   cache_replacement; while `tx_q.replacement` is set, a victim's probes,
   responses, MemWrites and MemAcks are directory or split replacement, as
   today; everything else is coherence. Make every `case` arm explicit.
3. `dgc_line_counters` counts accepted handshakes on each directory-side
   channel by opcode and cause (17 opcodes today, 19 after 3B). The cache pulses
   `empty_probe_targets` at a ProbeDone whose scan matched no valid line. It
   stays 0 under `notify`, since every registered agent holds a line of its
   unit, so this checks that claim.
4. Testbench: report every v4 name. `rtl_test.py` compares expected tuples by
   the 28 v3 names, not by position, so existing hand values stay unchanged
   (an allowed result-format change). Add hand-counted traffic from the README
   if it gains any.

Pass: `make model-dpi-test`, `make model-test`, lint and format, one
`make sim TEST=line_trace` per mode on `producer-consumer-v1`, `make rtl-test`
541/541 (558/558 as built) with every result `diagnostics_v4`, v3 counters
equal to stage 2's,
`make check`.

Resume: inspect `git diff` of `dgc_line_counters.sv`, `dgc_line_dir.sv`, the
DPI and the testbench; rerun the pass checks.

Risks: cause assignment in release and replacement transactions, and in dual
region replacement, must match the model message by message. About 90 more DPI
counter calls per record slow simulation a little.

## Phase 3B outline: forwarding and Upgrade (rows 6 and 7)

The detailed interface is a 0003 amendment, written before 3B and reviewed
before any RTL change: the FwdData channel, the Upgrade request, grant data
and dirty flags, and ProbeDone's forwarded bit. Then 3B.1 forwarding and 3B.2
Upgrade, each lifting its `cfg_sv` reject. That amendment,
[0003 section 6](../decisions/0003-line-rtl-interface.md#6-forwarding-and-upgrade-2026-11-15-phase-3b),
answers the questions below and supersedes this outline where they differ
(rows 3, 7, 8 and 12, and the cases). Cases (its "Tests"): 36
hand-counted (12 trace and config pairs at seeds 1–3), plus replays on
generated options twins (`exclusive`, `forward`, `permission`) of one config
per mode, small-capacity configs and the 4-agent set configs, and presets on
the forward and permission configs. As built: 209 new after 3B.1 (767 in all),
242 new after 3B.2 (800 in all), 284 new after the review fixes (842 in
all), 291 new after the final review (849 in all), and 292 new after the
delta review (850 in all).

Questions the amendment must answer, with the plan's recommendations:

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | FwdData channel shape | One output channel per cache, carrying the requester; `dgc_line_top` routes it to the requester's input. One transaction is active, so at most one FwdData is valid (asserted). It crosses no directory port, so `dgc_line_counters` counts it from the caches' channels |
| 2 | FwdData fields | 0007's ID, target line, full data and dirty flag, plus the transaction key and the responder, for SVA and the DPI |
| 3 | How does a holder know it may forward, and which line? Replacement probes also carry the demand's requester, and region probes carry a base | `probe_t` gains a forward bit (a demand probe with `forward`). Amendment: no new line field; `base` becomes `addr`, which carries the target line on demand probes, and the holder derives the base by alignment, as the protocol says |
| 4 | Order at the holder | Matching lines in address order as today; at the dirty target, FwdData, then for a GetS ProbeData of the same line, then the local change; ProbeDone last. The requester's FwdData input never waits on the directory, so this cannot deadlock |
| 5 | ProbeDone's forwarded bit | A `presp_t` bit, zero on ProbeData |
| 6 | Directory after a forwarded ProbeDone | Skip MemRead and the grant; accept Commit only after ProbeDone and any MemAck |
| 7 | `await_commit_q` and `PublishNotEarly_A` treat MemRead as "proposal final"; forwarding and permission-only grants remove that MemRead | Mark the proposal final when the probe phase ends (the last ProbeDone and its writebacks' MemAcks, or at once with no probes, as for an Upgrade from the only sharer), for every transaction |
| 8 | A forwarded region GetM has no `grant_t`, but sibling promotion needs the op and scope | The requester installs from FwdData by its own request (GetS: S clean; GetM: M dirty). Amendment: no promotion, asserted instead, because the requester holds no line of the unit (it is not in the M, b entry's mask) |
| 9 | Upgrade encoding | `UPGRADE = 3'd4` in `req_op_e` (the spare values exist for this); sent only for a write to an S line; the directory applies the GetM transition |
| 10 | Grant flags | One `grant_t` bit for "carries data", zero for a permission-only GrantM. No dirty bit on grants: directory data is always clean |
| 11 | DPI | Log each accepted FwdData (holder, requester, line, dirty) and compare with the model's events in order, as probes are |
| 12 | Watchdog | One more step per probe target for its FwdData. Amendment: 2 cycles per probe target, only with `forward`, so existing watchdog values stay |

Files: `dgc_pkg.sv` (new fields and opcode), the cache, directory, top and
counters, `validate_rtl_subset` in `model/src/config.cc` and the `cfg_sv` test,
the DPI and its test, `line_trace_tb.sv`, `pkg_check_tb.sv` (struct widths),
both SVA checkers, the binds and `tb/assertions/README.md`, `rtl_test.py`
(options twins),
`workloads/tests/README.md` (one sentence in 3B.2), 0003, and the RTL-subset
text in configuration and metrics. `dgc_tb_mem` is
unchanged: a forwarded GetM simply sends it nothing. Pass: as stage 3, with
the 2A forward and Upgrade traces first and all 558 earlier cases unchanged
(counters, cycles and watchdog values).
Resume: as stage 1, per substage. Risks: every channel struct widens, so
`pkg_check` widths change; the requester's two grant sources (directory or
holder); the moved "proposal final" point in the directory SVA.

## Decisions for Elliot

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | How do existing traces run at 4 agents? | `rtl_test.py` generates twins under `build/` (only `agent_count` changed) and checks the 2-agent hand counts on them, instead of committing about 15 near-duplicate configs |
| 2 | Which presets at 4 agents? | `handoff`, `bulk_shared`, `read_shared` (several sharers) and `random` (replacement with several holders), as in the stage 1 and 2 tables |
| 3 | RTL result format before the RTL counts v4 | `diagnostics_v3` counters with the 19-field configuration: a 9-field configuration cannot describe a 4-agent run |
| 4 | Where do the RTL's v4 counters go? | Stage 2B.3 (above), not 3B |
| 5 | Counters the RTL cannot produce | Report 0 for `silent_evictions` and software-cause messages always, and for `forwarded_lines` and `permission_only_grants` until 3B, as line mode reports the coarse-scope counters. `empty_probe_targets` is counted for real |
| 6 | DPI for per-set replacement state | One call per table, `dgc_{cache,dir,region}_replacement(…, set, word, bits)`, replacing the three pointer calls: one word with the way pointer for `round_robin`, 32 tree bits per word in the model's order for `tree_plru` (W can exceed 32 with one set) |
| 7 | Non-power-of-two sets in the RTL | One manual run with three sets to show the constant divisor works; the regression keeps power-of-two sets as row 4 says |
| 8 | `replacement_slots_examined`, `directory_line_probes`, `directory_region_probes` | Leave them out of the RTL. Metrics lists them as proposed; they are in neither v3 nor 0007's v4, and before Phase 1 the model did not count them (recheck). If Elliot wants them: define them per set in metrics (slots examined = ways inspected in the indexed set; one table probe per set search whose result is used), count them in the model, then add them to stage 3 with the other new counters |
| 9 | CPU and accelerator cache sizes in the RTL | 0007 lists only a generated `AGENTS` for the RTL. Support differing sizes in stage 1 (a `NumSlots` parameter per cache instance), since the 4-agent configs and the headline setup have them; otherwise `cfg_sv` keeps rejecting differing sizes |
