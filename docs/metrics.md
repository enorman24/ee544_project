# Metrics v1

Status: the shared diagnostic counters and JSON result format are accepted and
implemented in the C++ model and RTL for line, region, and dual modes: operation totals, cache
hits, data and permission misses, demand and release lookups, memory line reads
and writes, invalidations and dirty writebacks by cause, downgrades,
false_invalidated_lines, collateral_downgraded_lines, evictions and peak
occupancy for each table, and the split counters. The RTL counters are compared
with the model after every record (`make sim TEST=line_trace`). See
[0004](decisions/0004-region-mode-acceptance.md) for the region acceptance and
[0005](decisions/0005-dual-mode-acceptance.md) for dual mode, which runs in the
model and RTL.
tracking_bits is an accepted analytical calculation from the configuration
(see below); it is not emitted by the model. `scripts/compare_modes.py`
computes it from each run's configuration with the storage formula below and
selects equal-budget tables by whole sets.
Accepted in [0007](decisions/0007-realism-pass.md): the model emits the
`diagnostics_v4` counters in every mode, including software mode, which runs
in the model only. The counters of the three protocol options are defined
below.
`scripts/latency_estimate.py` and `scripts/cacti_estimate.py` implement the
modeled-latency (with the software cost C) and CACTI reporting rules from
saved results. The RTL counts `diagnostics_v4` too (below).
The software maintenance counters and the software cost C are accepted
(0007 row 15). Remaining counters and reporting rules are proposed; see the
[approved model plan](plans/2026-10-25-line-model.md) for the acceptance scope.
The [trace walkthrough](../workloads/tests/README.md) gives expected values
calculated by hand, not measurements.

## Measurement interval and run details

Start after cold reset, immediately before issuing the first trace record. Stop
at the final record's completion. Include internal replacements, split work,
and explicit maintenance; exclude setup, input parsing, and any diagnostic drain.
Only completed, error-free runs can enter comparison plots. Preserve failure
logs and seeds separately.

Record the mode, whether the run used the model or RTL (`backend`), the exact
trace SHA-256 hash, generator and seed, full configuration, command, tool
versions, source revision, and local changes. Also save a hash of the source
files: the Git commit alone misses uncommitted and untracked inputs.
These run details are stored under `provenance` in model results, including
`full_check_every`: how often the model replay ran its full scoreboard check
(1 is every record; larger values are for comparison runs, see the
[model README](../model/README.md#running-and-results)). Report it with any
result produced above 1.
Keep raw integer counters separate from calculated ratios and figures;
see [results](../results/README.md) for what to keep for the report.

## Model result format v1

`model_runner` prints a JSON object: `schema_version` 1, `status` `success`,
`backend` `model`, `mode` `line`, `region`, `dual`, or `software`, `measurement_scope`
`diagnostics_v4`, `completed_records`, `configuration` (all 19 effective
fields of the [configuration](configuration.md#fields), in that table's order,
including the same mode), and `counters`: the shared integer counters listed
above, then the `diagnostics_v4` additions below, one set for every mode.
`invalidated_lines` and `dirty_writeback_lines` remain nested by cause:
`coherence`, `cache_replacement`, `directory_replacement`, `split_replacement`,
and, in `diagnostics_v4` only, `software` (0 in hardware modes). No cycle
or latency fields and no memory dump.
`false_invalidated_lines` and `collateral_downgraded_lines` are 0 in line mode,
and in dual mode because it sends no REGION-scope probes. Each table reports
`peak_line_entries_live`/`peak_region_entries_live` and
`line_directory_evictions`/`region_directory_evictions`; an inactive table
reports 0, and so do the split counters and `split_replacement` outside dual
mode. `diagnostics_v3` replaced `diagnostics_v2`, which had one
`peak_entries_live` and `directory_evictions` for the active table and no split
fields.

`diagnostics_v4` is `diagnostics_v3` plus, in this order:

- `forwarded_lines`: lines a holder sent straight to a requester, one per
  accepted FwdData.
- `permission_only_grants`: GrantM messages sent without data, one per
  accepted Upgrade's grant.
- `silent_evictions`: clean victims replaced without a release message,
  counted when the cache reuses the slot.
- `empty_probe_targets`: ProbeS or ProbeI messages whose target cache holds
  no valid line in the probe's scope, counted at that target's ProbeDone.
- `traffic_by_opcode`: an object keyed by opcode, in the order GetS, GetM,
  Upgrade, PutS, PutM, GrantS, GrantM, ReleaseAck, ProbeS, ProbeI, ProbeData,
  ProbeDone, FwdData, Commit, CommitAck, MemRead, MemWrite, MemData, MemAck.
  Each holds one object per cause (`coherence`, `cache_replacement`,
  `directory_replacement`, `split_replacement`, `software`), and each of those
  holds `messages`, `control_bytes`, `payload_bytes`, and `logical_bytes`.
- `traffic_by_link`: the same four counts for each link class, summed over
  causes: `cache_to_directory`, `directory_to_cache`, `cache_to_cache`
  (FwdData only), `directory_to_memory`, and `memory_to_directory`.

Counting follows [Traffic](#traffic-data-movement-and-invalidation). Every
entry is present in every run. `forwarded_lines`, the FwdData row and
`cache_to_cache` are 0 unless `dirty_transfer` is `forward`;
`permission_only_grants` and the Upgrade row are 0 unless `upgrade_grant` is
`permission`; `silent_evictions` is 0 unless `clean_eviction` is `silent`.
Under `notify` every probe target holds a line of the unit, so
`empty_probe_targets` is 0 too. The `software` cause is
nonzero only in software mode, where every message has it.

RTL results (decision 0003, the DPI adapter's `dgc_finish`) use
the same object with `backend` `rtl`. After `counters` they add an `rtl` object:
`fairness_bound_cycles` (the protocol's F), `watchdog_cycles` and
`simulation_seed`. Their `measurement_scope` is `diagnostics_v4`, and every
counter must equal the model's for the same run, record by record. The RTL
counts each message by opcode and cause at its accepted handshake; the DPI
derives the byte counts and link totals from those message counts with the
byte rule below. FwdData crosses no directory port, so the RTL counts it, and
`forwarded_lines`, at each cache's FwdData handshake, and
`permission_only_grants` at each GrantM handshake without data, which the byte
rule then counts with no payload. The RTL subset has no silent eviction or
software cause, so those entries are 0 (`empty_probe_targets` is counted). No
latency fields yet: the RTL cycle latency rules below are still review draft
(the modeled-estimate paragraph is accepted, and it is not a result field). RTL
results do not yet save the inputs and build details that `make model-run` saves;
`make rtl-run` is not implemented.

`scripts/run_model.py` saves that object as `result.json`, adding `provenance`
(schema_version 1): run_id, UTC run time, invocation and runner argv, Python
version; original paths, captured names, SHA-256 and sizes of config, trace,
binary and build manifest; the full build manifest (per-file and aggregate input
hashes, compiler command/version, compile/link flags, Git commit and worktree
flag); `config_seed` (from the result); and `trace_generator`.
`trace_generator` is `unspecified` for traces supplied directly. With
`--trace-manifest` (`make workload-run`, or `make model-run
MODEL_TRACE_MANIFEST=...`), it is the generator's `manifest.json`, captured
like the other inputs. The run fails at stage `trace_manifest` unless:
- the manifest has every required field with the right type, with integer
  schema_version 1 and `synthetic: true`;
- its trace SHA-256 matches the trace;
- its `line_bytes`, `agents.agent_count` and `agents.cpu_agents` match the run
  configuration; and
- its READ/WRITE/HANDOFF `record_counts` equal the replayed operation
  counters.

Mode and capacities may differ, since one trace replays in every mode. The
parameters and source hashes are recorded as given, not re-derived. Failed
runs write `failure.json` with stage, message, and the same run details instead;
it is never a plot input.

## Operations and lookups

| Counter | Increment boundary |
| --- | --- |
| read_ops / write_ops / handoff_ops | Once per completed trace operation of that kind |
| cache_read_hits / cache_write_hits | Read in S/M or write in M at initial issue; software hit in any valid line |
| cache_data_misses | READ/WRITE initially finds target I (in software mode, no valid copy), regardless of later retries/stalls |
| cache_permission_misses | Hardware WRITE initially finds S; separate from data misses |
| directory_demand_lookups | Once per accepted GetS/GetM/Upgrade, including one that triggers a split |
| directory_release_lookups | Once per accepted PutS/PutM |
| directory_line_probes / directory_region_probes | Proposed, not emitted. Once per associative tag search in the named table |
| replacement_slots_examined | Proposed, not emitted. One per candidate slot inspected by free/victim selection |

If the proposed table-probe counters are added: classify table probes by
demand, release, or split/internal work; a dual demand or release counts one
line-table search, plus one region-table search when no line entry tracks the
target; RTL searches both tables in the same cycle, so count only searches
whose result is used; direct updates of an already located entry are not extra
tag probes; and slot iteration is counted separately, not as a tag search.

Local cache hits cause no directory demand lookup, and no software access
causes a directory lookup. Counter updates occur on accepted
work, not every stalled cycle; repeated valid cycles are not repeated requests.

## Traffic, data movement, and invalidation

Count messages once per accepted ready/valid transfer, by opcode and cause and
by link class (the endpoint kinds, not agent pairs). Multicast is one message
per destination. ProbeData is one message per returned dirty line; ProbeDone
is separate even for an empty probe. Also count memory_line_reads and
memory_line_writes at accepted memory requests, and dirty_writeback_lines by
cause. A probe return and subsequent
MemWrite are two transfers but one dirty cache line written back. With
forwarding, a forwarded GetS's ProbeData and MemWrite are likewise one
`dirty_writeback_lines.coherence`; a forwarded GetM's line never reaches
memory, so it counts no writeback, only its FwdData and `forwarded_lines`.

For comparable logical byte counts, use this explicit reference encoding:
5-bit opcode, 32-bit transaction ID, source and destination each
ceil(log2(A + 2)) bits, 32-bit address, and 1-bit scope. Agent IDs are
0..A-1; directory is A and memory is A+1. Round this common header up to whole
bytes for every message; unused fields are zero. Add B payload bytes for each
data-bearing message: PutM, GrantS, GrantM (except a grant without data),
ProbeData, FwdData, MemWrite, and MemData. For every A from 2 to 16 the header
is 74 to 80 bits, so 10 bytes. Forwarding's three new fields fit in header
space those messages leave unused, so they add no bits: ProbeDone's forwarded
bit and FwdData's dirty flag are encoded in the opcode field, which has 13 of
its 32 values free (traffic still counts them as ProbeDone and FwdData), and a
demand probe's requester is carried in the probe's source field, which would
otherwise always name the directory. A demand probe's address field carries the
target line ([protocol](protocol.md#direct-forwarding)).
This is an assumed logical encoding, not a claim about bus wiring or RTL flits.
Future physical-link measurements must be reported separately.

Expose control_bytes and payload_bytes by opcode and cause and by link class,
with their sum as logical_bytes. Cache-to-directory ProbeData and
directory-to-memory MemWrite both contribute payload bytes. Full-line grants on
upgrades (`upgrade_grant: data`) also contribute. Software cache/memory traffic
uses the same logical header cost and the same opcodes. Its MemRead and
MemWrite count as `directory_to_memory` and its MemData and MemAck as
`memory_to_directory`: in software mode these links run between the cache and
memory. Trace records,
local cache changes, and internal metadata writes are not network messages.

Use causes `coherence`, `cache_replacement`, `directory_replacement`,
`split_replacement`, and `software`. In hardware modes each transfer has one
primary cause, and responses inherit their initiating transaction/probe's
cause. In software mode every message has cause `software`, because a software
cache sends only memory requests, which belong to no coherence transaction.
Its line counters still name the reason: a replaced line counts under
`cache_replacement` in `invalidated_lines` and `dirty_writeback_lines`, and
HANDOFF maintenance under `software`. Traffic from a
line-table victim evicted to make room for a split is split_replacement, even
though it uses the ordinary eviction mechanism; region-table victims are
directory_replacement.

Count invalidated_lines.<cause> for each actual valid cache line changed to I,
not for empty probes or an already invalid line. A silent eviction counts
`invalidated_lines.cache_replacement` and `silent_evictions` and sends no
message. Coherence ProbeI differs from
ProbeS: a downgrade is not an invalidation. Expose downgraded_lines and
collateral_downgraded_lines separately; a collateral downgrade affects a line
other than the demand's target due to coarse scope. Collateral downgrades are a
subset of downgraded_lines, and false invalidations (below) are a subset of
invalidated_lines.coherence.

false_invalidated_lines is the number of actual valid cached lines invalidated
by a demand-triggered coarse ProbeI whose line address differs from the demand's
target line. It measures collateral scope effects, not how soon a line is
reused. Replacement and software invalidations are excluded and reported under
their own causes. A region probe with no non-target cached lines has zero false
invalidations. Preserve the trigger's address and reason to classify each event.

## Modeled CXL.cache traffic

Pass `--cxl-traffic` to the standalone model runner or `scripts/run_model.py`.
The report models one CPU and one Type 1 accelerator sharing host DRAM.
It supports line and dual modes with 64-byte lines, memory-mediated dirty
transfers, data-bearing grants, and clean eviction notifications.

The optional top-level `cxl_traffic` object records logical
`events_by_opcode` by cause and data payload bytes in each direction.
A cache-directory event crosses the link when its cache participant is
the accelerator. For example, a CPU read can trigger a remote snoop if
the accelerator holds the line. Host-local snoops, host DRAM operations,
and internal commit messages contribute zero link traffic. The report
counts the project's logical coherence events and data bytes. CXL framing,
wire overhead, and timing are outside this measurement.

The comparison reports demand requests (`GetS`, `GetM`), snoops
(`ProbeS`, `ProbeI`), the subset of snoops due to directory or split
replacement, and payload bytes in both directions per 1,000 reads and
writes. The raw CSV includes counts by opcode and cause.

## Split and capacity work

| Counter | Definition |
| --- | --- |
| split_line_allocations | Line entries created by splits, counted at Commit |
| split_owner_transfers | Splits whose target's presence bit was set, so the owner was probed; the rest are first uses of an unshared line. With `clean_eviction: silent` the bit may be stale; it still counts, because split counters follow directory state |
| line_directory_evictions / region_directory_evictions | Reused valid directory entries in that table |
| peak_line_entries_live / peak_region_entries_live | Maximum valid published entries in that table |

Line mode uses only the line table and region mode only the region table.
Each table has one eviction cause per mode, so per-table evictions also give
the cause: line-table victims are `split_replacement` in dual mode and
`directory_replacement` in line mode; region-table victims are
`directory_replacement`. Expose latency spent
splitting separately in RTL if the implementation supports that attribution;
the functional model reports work counts only.

## Configured metadata storage

Report capacity bits independently of live/peak occupancy. Let W be 32 (address bits),
T_L = W - log2(B), T_R = W - log2(B * R), and p(n) = ceil(log2(n)), with p(1)=0.
A table of N entries and w ways has S = N / w sets. Its set index supplies
part of the unit number, so it stores tags of T' = T - floor(log2(S)) bits:
the stored tag is the unit number divided by S, which is below
2^T / S <= 2^(T - floor(log2(S))). One set keeps the full unit tag. Let T'_L
and T'_R be the line and region tags of the configured tables.

- A line slot costs 1 valid + T'_L tag + 2 state + A permission bits.
- A region-mode slot costs 1 valid + T'_R tag + 2 state + A permission bits.
- A dual region slot costs 1 valid + T'_R tag + p(A) owner + R presence bits.
- Replacement state is not counted: neither `round_robin` pointers nor
  `tree_plru` bits.

Thus provisioned tracking_bits are:

```text
line:   L * (1 + T'_L + 2 + A)
region: E * (1 + T'_R + 2 + A)
dual:   L * (1 + T'_L + 2 + A)
      + E * (1 + T'_R + p(A) + R)
software: 0 hardware-directory tracking bits
```

A split is an ordinary transaction, so dual mode adds no split workspace.

These analytical formulas cover tracking state only. Report
cache tags/state/dirty bits, common transaction control/IDs/acknowledgment masks,
and data buffers as separate categories when implementations determine their
sizes. Do not label tracking_bits as total controller area or synthesized area.
Cache data storage is summed per agent:
(cpu_agents * cpu_cache_lines + (A - cpu_agents) * accel_cache_lines) * B * 8
bits. Capacity comparisons hold cache geometry fixed. Occupancy is not
provisioned storage.

For the example configuration (one set per table), tracking_bits are 496
(line: 16 * 31), 116 (region: 4 * 29), and 616 (dual: 496 + 4 * 30). These
unequal budgets are initial test examples, not evidence of savings.
Equal-entry comparisons must show their resulting bit budgets. Equal-budget
selection keeps each table's ways and picks the largest whole number of sets
whose bits fit the budget (entries = sets * ways), so each mode lands within
one set of it; a fully associative base table (ways equal to entries) stays at
one set, so its ways follow the chosen entries. Report the achieved bits.

## Area and energy estimate

CACTI 7 (`make cacti`) estimates area and energy at 22 nm, one CACTI array per
active directory table:

- Tag bits are T' from [the storage formula](#configured-metadata-storage);
  the block is the entry's other bits, rounded up to whole bytes; associativity
  is the table's ways, using CACTI's fully associative option when the table
  has one set.
- CACTI has no tag-only directory array, so this is an approximation; say so
  with every result. Check 22 nm against CACTI 7's supported nodes before
  relying on it.
- Report area, read and write energy per access, and leakage. Dynamic energy =
  lookups * read energy + updates * write energy, per table.
- Label the numbers "CACTI estimate", never synthesized area, and report
  tracking_bits beside them.

## Latency and software maintenance

RTL operation latency is completion_edge - issue_edge in clock cycles, including
cache lookup, stalls, replacement, splits, and acknowledgments. Define issue as
the edge where the driver/cache request handshake accepts the record, completion
as the edge where the driver accepts its completion. Report count, sum, and max
by operation type, plus total trace cycles from first issue to final completion.
Report driver gaps separately. A functional model leaves cycle fields absent;
do not emit invented zero-cycle latency or mix modeled estimates with RTL cycles.

A modeled latency estimate comes from a script that reads a run's counters
and a published coefficient file. It never goes in `result.json`, and every
report labels it "modeled". The model is additive: each message and memory
access costs its coefficient and all of them are sequential. That is close
for this machine, which runs one trace operation at a time, but hardware could
overlap probes to several sharers, so state this assumption with every
estimate. Report a sweep over the coefficients, not one setting. RTL cycle
fields are separate measurements outside this estimate.

Software maintenance counters include handoff_ops, software_flush_lines (dirty
producer lines actually written, reported as `dirty_writeback_lines.software`),
invalidated_lines.software (consumer lines invalidated by a HANDOFF), and flush
payload bytes B * software_flush_lines (the `software` MemWrite payload of the
flushes). Clean/absent producer lines cause no flush.
Ordinary dirty replacement writes are separate from explicit flushes: they count
as `dirty_writeback_lines.cache_replacement`. Both software counters are 0 in
hardware modes, where HANDOFF does no maintenance. Software mode's
`tracking_bits` is 0 and it counts no directory lookups.

Synchronization/instruction overhead is not implemented by this trace-driven
machine. If estimating software cost, publish units and all coefficients, e.g.
C = handoff_ops * c_handoff + software_flush_lines * c_flush
  + invalidated_lines.software * c_invalidate, with memory-transfer costs stated
as included or added separately. c_handoff must account for the chosen cache
scan/synchronization assumptions. There are no default coefficients. Do not
present maintenance message counts or estimated C as measured instruction time.

`scripts/latency_estimate.py` reports C as its own component of a software-mode
estimate, and 0 in hardware modes. The flushes' memory traffic is added
separately, by the message and memory-write components, so c_flush and
c_invalidate cover only the per-line maintenance work. Its three coefficients
are labeled assumptions in the coefficient file and are swept like the others.

## Comparison discipline

Use identical useful operations, handoffs, cache geometry, initial data, and
scheduling for each mode. Report backend explicitly. Compare returned data and
architectural outcomes across modes; traffic and backing-memory state may differ.
Include private uncontended data and same-region/different-line sharing in the
later workload suite, alongside the four proposed synthetic workload patterns.
Never describe synthetic traces as full GEMM or LLM application execution.
