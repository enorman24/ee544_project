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
selects equal-budget tables by whole sets; its [storage budgets](#storage-budgets)
and [comparison summaries](#comparison-summaries) are accepted.
Accepted in [0007](decisions/0007-realism-pass.md): the model emits the
`diagnostics_v4` counters in every mode, including software mode, which runs
in the model only. The counters of the three protocol options are defined
below.
`scripts/latency_estimate.py` and `scripts/cacti_estimate.py` implement the
modeled-latency (with the software cost C) and CACTI reporting rules from
saved results. The RTL counts `diagnostics_v4` too (below). The RTL cycle
latency rules are accepted and implemented: RTL trace results carry measured
latency fields (below), and model results never do.
The software maintenance counters and the software cost C are accepted
(0007 row 15). The [model-only counters](#model-only-counters), miss causes,
bypass-eligible lookups and owner-region lookups, are accepted and implemented
in the model only; the
RTL does not count them. The [owner bypass counters](#owner-bypass-counters)
and [storage](#owner-bypass-storage) are accepted in
[0008](decisions/0008-owner-bypass.md) and implemented in the model and
`scripts/compare_modes.py`. The [sectored region counters](#sectored-region-counters)
and [storage](#sectored-region-storage) are accepted in
[0010](decisions/0010-sectored-region.md) and implemented in the model and
`scripts/compare_modes.py`. The [dual variant counters](#dual-variant-counters)
and [storage](#dual-variant-storage) are accepted in
[0009](decisions/0009-mgd-dual-variant.md) and implemented in the model and
`scripts/compare_modes.py`.
Remaining counters and reporting rules are proposed; see the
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
`diagnostics_v4`, `completed_records`, `configuration` (all 25 effective
fields of the [configuration](configuration.md#fields), in that table's order,
including the same mode), and `counters`: the shared integer counters listed
above, then the `diagnostics_v4` additions below, one set for every mode.
`invalidated_lines` and `dirty_writeback_lines` remain nested by cause:
`coherence`, `cache_replacement`, `directory_replacement`, `split_replacement`,
and, in `diagnostics_v4` only, `software` (0 in hardware modes). After
`counters` comes `model_only_counters`, which is outside the measurement scope:
`data_miss_causes` and `permission_miss_causes`, each an object of causes in
the order [below](#model-only-counters), then `bypass_eligible_lookups`,
`owner_region_lookups`, the [`bypass` object](#owner-bypass-counters), and the
[`dual_variant` object](#dual-variant-counters). No
cycle or latency fields and no memory dump.
`false_invalidated_lines` and `collateral_downgraded_lines` are 0 in line mode,
and in dual mode and with [sectored](#sectored-region-counters) region entries
because they send no demand REGION-scope probes (the owner bypass's sweep is a
replacement probe). Each table reports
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
`empty_probe_targets` is 0 too, except with the
[owner bypass](#owner-bypass-counters). The `software` cause is
nonzero only in software mode, where every message has it.

RTL results (decision 0003, the DPI adapter's `dgc_finish`) use
the same object with `backend` `rtl` and without `model_only_counters`. After
`counters` they add an `rtl` object:
`fairness_bound_cycles` (the protocol's F), `watchdog_cycles` and
`simulation_seed`. Their `measurement_scope` is `diagnostics_v4`, and every
counter must equal the model's for the same run, record by record. The RTL
counts each message by opcode and cause at its accepted handshake; the DPI
derives the byte counts and link totals from those message counts with the
byte rule below. FwdData crosses no directory port, so the RTL counts it, and
`forwarded_lines`, at each cache's FwdData handshake, and
`permission_only_grants` at each GrantM handshake without data, which the byte
rule then counts with no payload. The RTL subset has no silent eviction or
software cause, so those entries are 0 (`empty_probe_targets` is counted).

The `rtl` object of a trace run (`line_trace`) also holds the measured cycles
of [Latency and software maintenance](#latency-and-software-maintenance),
counting clock edges from reset. Issue is the edge where the cache accepts the
record's `op_req`; completion is the edge where the driver accepts its
`op_done`. `latency_cycles` has one object per operation type present in the
trace (`read`, `write`, `handoff`), each `{"count", "sum", "max"}` of
completion - issue. `trace_cycles` is the final completion minus the first
issue. `driver_gap_cycles`, `{"count", "sum", "max"}` of each issue minus the
previous record's completion, is present only with two or more records, so
`trace_cycles` is the latency sums plus the gap sum. A type with no records
gets no object, never zeros. The model never writes these fields and no
comparison with the model reads them; the modeled estimate is not a result
field. RTL
results do not yet save the inputs and build details that `make model-run` saves;
`make rtl-run` is not implemented.

`scripts/run_model.py` saves that object as `result.json`, adding `provenance`
(schema_version 1): run_id, UTC run time, invocation and runner argv, Python
version; original paths, captured names, SHA-256 and sizes of config, trace,
binary and build manifest (with `--shared-binary`, which `make compare` uses
to keep one copy per experiment, the binary's captured name is that shared
copy's path); the full build manifest (per-file and aggregate input
hashes, compiler command/version, compile/link flags, Git commit and worktree
flag); `config_seed` (from the result); and `trace_generator`.
`trace_generator` is `unspecified` for traces supplied directly. With
`--trace-manifest` (`make workload-run`, or `make model-run
MODEL_TRACE_MANIFEST=...`), it is the generator's `manifest.json`, captured
like the other inputs. The run fails at stage `trace_manifest` unless:
- the manifest has every required field with the right type, with integer
  schema_version 1 and a boolean `synthetic`: `true` for a generated pattern,
  `false` for a trace converted from a traced program run (see
  [real traces](../workloads/real/README.md#manifest)), whose manifest must also
  name the program (`program` with nonempty `name`, `source_sha256` and
  `binary_sha256`) and the tracer (`tracer` with nonempty `tool` and `version`;
  with SCALE-Sim accelerator phases it is Lackey, which traced the CPU phases,
  and `accelerator_model`, recorded but not checked, names SCALE-Sim);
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
directory_replacement. In dual mode's shared pool a victim of either type takes
the cause of the allocation instead ([dual variant counters](#dual-variant-counters)).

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
`directory_replacement`. Dual mode's shared pool has one table and both
causes ([dual variant counters](#dual-variant-counters)). Expose latency spent
splitting separately in RTL if the implementation supports that attribution;
the functional model reports work counts only.

## Model-only counters

The model counts these in every mode, outside `diagnostics_v4`. The RTL does
not count them, so the DPI never compares them and RTL results omit them. The
[trace walkthrough](../workloads/tests/README.md#miss-causes-and-bypass-eligible-lookups)
gives hand-calculated examples.

### Miss causes

Every cache miss gets exactly one cause: the latest change to that line in the
requester's own cache, which the model records per agent and line from the
fills, downgrades and invalidations of each step. Data-miss causes sum to
cache_data_misses and permission-miss causes to cache_permission_misses, so in
hardware modes all causes together sum to directory_demand_lookups (plus
`bypassed_misses` with the [owner bypass](#owner-bypass-counters)). Software
mode has misses but no lookups. Unlike invalidated_lines, where false
invalidations are a subset of `coherence`, these causes are disjoint.

`data_miss_causes`, for a READ or WRITE that finds no valid copy:

| Cause | The line's latest change in the requester's cache |
| --- | --- |
| cold | None: the agent has not held the line since cold reset |
| cache_replacement | Its own cache replaced it, with a release or silently |
| coherence | A demand's ProbeI for that line invalidated it |
| false_invalidation | A coarse region-mode ProbeI for another line invalidated it (the false_invalidated_lines case) |
| directory_replacement | Replacing the entry that tracked it sent a ProbeI: a line- or region-mode entry, or a dual region entry (in the shared pool, any entry a region allocation replaced) |
| split_replacement | Replacing a dual line entry to make room for a split sent a ProbeI (in the shared pool, any entry a split's allocation replaced) |
| software | A software-mode HANDOFF invalidated it |

`permission_miss_causes`, for a hardware WRITE that finds S:

| Cause | Why the copy is S |
| --- | --- |
| shared_grant | The agent's own miss installed it S, and it has not had M since: it never had write permission. With `read_grant: shared` every S fill is this; with `exclusive`, an S grant that found no other agent registered (a coarse region-mode S entry naming only the requester) |
| coherence | A demand's ProbeS for that line downgraded it from M |
| collateral_downgrade | A coarse region-mode ProbeS for another line downgraded it (the collateral_downgraded_lines case) |
| sharer_present | With `read_grant: exclusive`, its own miss installed it S because another agent was registered for the line: in the line entry's mask (line mode, a dual line entry, or a sectored entry's line mask), as the dual region owner of a present line that the miss split out (or of any line of a granted or revoked [bypass](protocol.md#split-revocation) entry, since its split starts M, {owner}), or in the coarse region-mode entry's mask while holding the line |
| region_sharer | With `read_grant: exclusive`, a coarse region-mode miss installed it S because other agents were in the region entry's mask, none of them holding the line |

The fill is classified when the GetS is looked up, by the directory state it
found (`found_entry`, after the requester's own victim release). The test is
whether the reader would have been granted M had no other agent been
registered. With a shared grant it would not: S is the requester's own grant
choice, so every S fill is `shared_grant`, whoever else holds the line. With an
exclusive grant a lone reader gets M (MESI's E), so an S grant that found
another agent was forced by that agent. For example, on line-exclusive.yml:
the CPU reads A (GetS, GrantM: A M{CPU}); the accel reads A (ProbeS CPU,
GrantS: A S{CPU, accel}); the accel writes A (GetM, ProbeI CPU). Without the
CPU, the accel's read would have got M and its write would have hit, so the
miss is `sharer_present`. A coarse region entry does not record lines, so
coarse region mode asks the other agents' caches: if none holds the target, a
line directory would have granted M, and the miss is `region_sharer`, a cost of
coarse tracking like `collateral_downgrade`. Line, dual line and sectored
entries go by the mask, the directory state, so under `clean_eviction: silent`
a stale registration counts as `sharer_present`, while in coarse region mode an
agent that dropped the line silently does not hold it.

Edge cases:
- The most recent change wins. A line downgraded and later replaced by its own
  cache misses as `cache_replacement`.
- An invalidation or downgrade explains a miss only if the agent uses the line
  again, so each cause is at most its invalidation or downgrade counter.
- A silent eviction is the agent's own replacement. A later probe that finds
  nothing changes nothing.
- Region-mode promotion turns S lines into M without a miss; only a downgrade
  takes M away again.
- An Upgrade is a permission miss like a GetM on an S copy. With
  `read_grant: exclusive`, a lone reader gets M, so its first write after
  another agent's read is `coherence`, where a shared grant makes it
  `shared_grant`; the other agent's own later write is `sharer_present`.
  Dual region grants are M too.

### Bypass-eligible lookups

`bypass_eligible_lookups` counts demand lookups (GetS, GetM, Upgrade) whose
requester already held, by directory state at the lookup, region permission
enough for the access, and that send no probe and change no directory state
in any mode. An HSC-style region permission buffer at the cache could have
skipped the directory for these, reading memory directly, and the directory
would end in the same state:

- Region mode with coarse entries: the region entry is M with the requester as
  owner, or, for a GetS, S with the requester in its mask. These rows send no probe and change
  no state, and memory is current for the target: the only possible writer is
  the requester, which does not hold it. An Upgrade is never eligible, since S
  does not permit a write. A GetS that finds S without the requester in the
  mask adds it, so it is not eligible.
- Dual mode: no line entry tracks the target, the region entry is the
  requester's own (the "Region entry owned by a" row), and the target's
  presence bit is already set. A lookup that finds the bit clear sets it, and
  a later split reads that bit to decide whether to probe the owner
  ([dual split](protocol.md#dual-grain-mode) step 2), so a buffer that
  skipped it would leave the bit clear and the split would miss the owner's M
  copy. A line entry for the target is not eligible, even one naming only the
  requester: the line was split out of the region, so region permission no
  longer covers it. Allocating a new region entry is not eligible either.
  With `clean_eviction: notify` a set bit means the owner holds the line: the
  owner's release clears the bit, so it can miss only on a line whose bit is
  clear. Its accesses to set-bit lines hit, and dual mode counts 0; only
  `silent` runs, whose bits can be stale, count dual lookups, and with
  [lazy merge](#dual-variant-counters) the owner's write to a merged S line. A dual owner
  bypass needs conservative presence instead, which
  [owner-region lookups](#owner-region-lookups) measure.
- Line mode and [sectored](#sectored-region-counters) region entries: 0 by
  definition. A line-mode agent holds permission only per line, and a region
  buffer tracks regions, of which line mode has none; a sectored entry grants
  no region permission. Software
  mode: 0, since it makes no lookups.

Eligibility follows directory state, so under `clean_eviction: silent` a
stale registration still counts: memory is current, because a silently
dropped line was clean. The count is an upper bound on what a region buffer
saves, never saved lookups, for a buffer whose permission ends when the
directory drops the agent's registration: a region-mode release with the
last-line bit, a dual release that empties the presence bits, a split's last
presence bit, or a region replacement. A buffer that kept permission past
those releases could skip more misses than this counts, and `silent` runs,
which keep clean registrations, come closer to it. A real buffer is also finite
and must be probed and filled by a grant, and a skipped lookup would not touch
the directory's replacement state. Line and region modes have no such buffer;
dual mode's [owner bypass](protocol.md#owner-bypass) is one, with
conservative presence, and its saving is `bypassed_misses`.

### Owner-region lookups

`owner_region_lookups` counts dual-mode demand lookups (GetS and GetM) that
find no line entry for the target and the requester's own region entry (the
"Region entry owned by a" row), whatever the target's presence bit says.
Allocating a new region entry does not count. An Upgrade finds a line entry,
so it counts only after a [lazy merge](#dual-variant-counters) has put its S
copy under a set bit. Line, region and software mode count 0.

It is the input to the owner-bypass bound under conservative presence, not an
upper bound for the protocol without the bypass. The
[owner bypass](protocol.md#owner-bypass) lets the owner skip the directory
on a miss in a region it owns. The directory then never sets that line's
presence bit, so it must treat every line of a bypass-granted region as
possibly present: a split probes the owner whatever the bit says, and the
owner answers ProbeDone if it holds nothing. That is a protocol change,
paid for in probes. Under it every lookup this counter names could be
skipped, while today each one sets a presence bit that a later split reads,
which is why the strict
[bypass-eligible count](#bypass-eligible-lookups) excludes it. Each
bypass-eligible dual lookup is also an owner-region lookup. Counters for the
bypass are [below](#owner-bypass-counters).

### Owner bypass counters

Status: **accepted** in [0008](decisions/0008-owner-bypass.md) and emitted by
the model. A `bypass` object comes last in `model_only_counters`, after
`owner_region_lookups`, with these keys in this order. Every key is present in
every run and is 0 outside dual mode or with `owner_bypass_entries: 0`. The
RTL rejects bypass configurations, so nothing here is compared with the RTL.

| Counter | Counted at |
| --- | --- |
| bypassed_misses | Each data miss served by a bypass read, at its install |
| bypass_grants | Each GrantM sent with the grant bit, re-grants included |
| bypass_grants_refused | Each "Neither" allocation with bypass on that starts in none because a line entry tracks a line of the region |
| bypass_revocations | An object: `split` counts granted entries revoked by a split, at Commit; `region_replacement` counts granted victims swept |
| bypass_stale_probes | Each line-scope probe sent to the owner only because of the bypass: a split of a granted or revoked entry whose target's presence bit was clear, and each later probe of that line to the owner while it is registered only by such a split of a GetS that found it holding nothing, until its own demand for the line or a ProbeI ends that. Sweeps count in `bypass_sweep_probes` instead |
| bypass_sweep_probes | REGION-scope sweep ProbeIs, one per granted or revoked victim |
| bypass_unseen_releases | Accepted owner releases of a line whose presence bit was clear and no line entry tracks |
| bypass_table_evictions | Valid tags dropped from a full bypass-table set to install another |

Effects on the accepted counters, with bypass on:

- A bypassed miss counts `cache_data_misses` and `memory_line_reads`, but no
  `directory_demand_lookups`. So in dual mode the miss causes sum to
  `directory_demand_lookups` + `bypassed_misses`. A bypass fill is the line's
  latest change, like a grant install.
- `bypass_eligible_lookups` and `owner_region_lookups` keep their definitions
  and count only lookups that reach the directory; a bypassed miss counts in
  neither.
- Bypass MemRead and MemData have cause `coherence` and count on
  `directory_to_memory` and `memory_to_directory`, as software mode's do. A
  bypass MemRead uses a transaction ID of its requester.
- The grant bit (GrantM) and revoke bit (ProbeS, ProbeI) use three more free
  opcode values, so they add no header bytes and still count as GrantM, ProbeS
  and ProbeI.
- **Sweep header.** A sweep ProbeI's header is the common header plus the R
  mask bits, rounded up to whole bytes together:
  ceil((70 + 2 * ceil(log2(A + 2)) + R) / 8) bytes. At A = 2, R = 4 that is
  78 bits, still 10 bytes; at A = 5, R = 16 it is 92 bits, 12 bytes. Its
  ProbeData and ProbeDone keep the common header.
- Sweep traffic and invalidations have cause `directory_replacement` (in the
  shared pool, the allocation's cause: [dual variant counters](#dual-variant-counters)). Masked
  lines are outside the sweep's scope: they are never invalidated or counted.
- `empty_probe_targets` uses the unmasked lines as a sweep's scope. It can be
  nonzero under `notify`: a split probe of a line the owner does not hold, or
  a sweep of an entry whose owner holds no unmasked line.
- `false_invalidated_lines` and `collateral_downgraded_lines` stay 0 in dual
  mode: a sweep is a replacement probe, which the false-invalidation count
  excludes, and a ProbeI, not a downgrade.
- `split_owner_transfers` still counts only splits whose presence bit was set;
  the clear-bit probes are `bypass_stale_probes`.

### Dual variant counters

Status: **accepted** in [0009](decisions/0009-mgd-dual-variant.md) and
emitted by the model. A `dual_variant` object comes last in `model_only_counters`,
after `bypass`, with these keys in this order. Every key is present in every
run and is 0 outside dual mode or with its option off
([lazy merge, shared pool](protocol.md#dual-variant-lazy-merge-and-shared-pool)).
The RTL rejects both options, so nothing here is compared with the RTL. The
three configuration fields follow `region_entry` in results (25 fields).

| Counter | Counted at |
| --- | --- |
| line_entry_merges | Each line-entry victim merged instead of probed, at Commit |
| unmerged_single_sharer_victims | With merge on, each line-entry victim whose mask names one agent and that was probed because no published region entry of that agent covers its region |
| merged_line_upgrades | Each GetM or Upgrade answered by the requester's own region entry while the requester holds the target in S |
| pool_peak_entries_live | With the pool, the maximum valid published slots of both types together, after each Commit: a split's new line entry and the region entry its Commit frees never count together |
| region_entries_evicted_by_splits | With the pool, each region-entry victim of a split's allocation |
| line_entries_evicted_by_region_allocations | With the pool, each line-entry victim of a "Neither" row's allocation, merged or probed |

`unmerged_single_sharer_victims` bounds what a merge that also created region
entries could add. The last two are the victim-and-cause pairs that two
tables cannot produce.

Effects on the accepted counters, with `dual_merge: lazy`:

- `line_directory_evictions` counts a merged victim like any other replaced
  line entry, so an eviction no longer implies a probe. A merge sends no
  message and counts no invalidation, writeback or traffic.
- A merge changes no cache, so it is never a line's latest change for the
  [miss causes](#miss-causes). The owner's later write to a merged S line is a
  permission miss with the cause its S copy already had.
- That write (a GetM or an Upgrade) counts `directory_demand_lookups`,
  `owner_region_lookups` and `bypass_eligible_lookups`: it finds its own
  region entry with the bit set, probes nobody and changes no directory
  state. So an Upgrade can now be an owner-region lookup, and dual mode's
  bypass-eligible count is no longer 0 under `notify`. With
  `upgrade_grant: permission` it also counts `permission_only_grants`.
- `split_owner_transfers` still counts splits that found a set bit. The
  owner's copy may be S; the ProbeS then counts no `downgraded_lines` and no
  writeback, and no `empty_probe_targets`, because the owner holds the line.
- With the owner bypass, a merge keeps the owner's registration, so the
  stale-owner state behind `bypass_stale_probes` continues through it: a
  later split's probe of the merged line to an owner that still holds nothing
  counts there, once. Besides the two endings in that counter's definition,
  the state ends when the region entry holding the merged bit is freed or
  replaced; otherwise a later split of a clear-bit line would count its one
  probe twice. No other `bypass` counter is affected.

With the pool on:

- `line_directory_evictions` and `region_directory_evictions` count victims by
  entry type, and `peak_line_entries_live` and `peak_region_entries_live`
  count live entries by type; each peak can reach P.
  `pool_peak_entries_live` is the peak of their sum, not the sum of the peaks.
- Evictions no longer give the cause
  ([Split and capacity work](#split-and-capacity-work)). A victim's traffic,
  invalidations and writebacks take the cause of the allocation:
  `split_replacement` when a split needed the slot, `directory_replacement`
  when a "Neither" row's region entry did, whatever the victim's type.
- The data-miss causes follow: `split_replacement` means a split's allocation
  replaced the entry that tracked the line (a line entry or a region entry),
  and `directory_replacement` means a region allocation did.
- With the owner bypass, a sweep takes the allocation's cause too, so it can
  be `split_replacement`. `bypass_sweep_probes` and
  `bypass_revocations.region_replacement` count swept victims whatever the
  cause.

### Sectored region counters

Status: **accepted** in [0010](decisions/0010-sectored-region.md) and
implemented in the model. [Sectored region entries](protocol.md#sectored-region-entries)
add no counter. The only new result key is the `region_entry` configuration
field, after `owner_bypass_ways` (22 fields); `mode` stays `region`. With
`region_entry: sectored` the accepted counters behave as follows:

- `false_invalidated_lines` and `collateral_downgraded_lines` are 0, because
  no demand probe has REGION scope. So are the data cause `false_invalidation`
  and the permission causes `collateral_downgrade` and `region_sharer`. Report
  these as not possible, never as a measured gain; the measured result is what
  the larger entry costs.
- `invalidated_lines.coherence` and `downgraded_lines` count only a demand's
  target line.
- Miss causes follow the line-entry rules. A fill is classified by the target
  line's own mask at the lookup, after the requester's victim release:
  `sharer_present` and `shared_grant` are decided as for a line entry, so
  under `clean_eviction: silent` a stale registration counts as
  `sharer_present` (coarse region mode asks the caches instead). A line the
  entry's replacement ProbeI invalidated misses as `directory_replacement`.
- `bypass_eligible_lookups` is 0 by definition, as in line mode: a sectored
  entry grants no region permission that a buffer could hold.
  `owner_region_lookups` and the `bypass` object are 0, as in every
  region-mode run.
- `region_directory_evictions` and `peak_region_entries_live` keep their
  meaning; the line-table and split counters stay 0. An entry freed by a
  release and later reused is not an eviction. Copies lost per replaced entry
  is `invalidated_lines.directory_replacement` over
  `region_directory_evictions`.
- `empty_probe_targets`: a demand probe's scope is its target line and a
  replacement probe's scope is the region. Under `notify` every probed agent
  holds a line in scope, so the count is 0; under `silent` either probe can
  find nothing.
- Every message keeps the common header. Replacement traffic, invalidations
  and writebacks have cause `directory_replacement`.

When neither run replaces a directory entry, every counter equals line mode's
except the two table peaks ([line equivalence](protocol.md#sectored-invariants)).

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

### Owner bypass storage

Status: **accepted** in [0008](decisions/0008-owner-bypass.md) and
implemented in `scripts/compare_modes.py`. With bypass
on, a dual region slot adds g = 2 bypass-state bits (g = 0 when off), and the
agents' bypass tables are reported separately from tracking_bits. With N_b =
`owner_bypass_entries` and W_b = `owner_bypass_ways`:

```text
dual:              L * (1 + T'_L + 2 + A) + E * (1 + T'_R + p(A) + R + g)
bypass_table_bits: A * N_b * (1 + T_R - floor(log2(N_b / W_b)))
```

`bypass_table_bits` totals all A agents: a valid bit and a region tag per
entry, set index removed. On the example configuration dual's 616 bits become
624; a 16-entry, one-set table is 16 * 25 = 400 bits per agent, 800 for two.
At equal budget the dual tables share B with g counted, as
[below](#storage-budgets). One charged variant also subtracts the agent
tables: each dual table gets (B - bypass_table_bits) / 2, and a budget that
leaves no set stops the experiment by the usual rule. `compare_modes.py` runs
these as modes `dual_bypass` and `dual_bypass_charged`, with the experiment's
table size ([configs/](../configs/README.md#experiments)); plain `dual` stays off.

### Dual variant storage

Status: **accepted** in [0009](decisions/0009-mgd-dual-variant.md) and
implemented in `scripts/compare_modes.py`. Lazy merge adds no bits. A [pool](protocol.md#shared-pool) slot
is a valid bit, a type bit, and the larger of the two entry bodies. Both tags
lose the pool's set-index bits: with S = P / W sets,
T'_L = T_L - floor(log2(S)) and T'_R = T_R - floor(log2(S)). With g the
bypass-state bits (0 or 2):

```text
dual, pool: P * (2 + max(T'_L + 2 + A, T'_R + p(A) + R + g))
```

The smaller type's padding is charged: it is the price of mixing two sizes in
one table. One-set sizes, in bits:

| Sizes | Line entry | Dual region entry | Pool slot |
| --- | --- | --- | --- |
| A = 2, R = 4 (`default.yml`) | 31 | 30 | 32 |
| A = 5, R = 16 (headline) | 34 | 42 | 43 |

For the [CACTI estimate](#area-and-energy-estimate) the pool is one array
with tag bits T'_L and the rest of the slot as the block.

At equal budget the pool gets the largest whole number of sets within the
whole budget B, with the base line table's ways; there is no half.
`compare_modes.py` runs `dual_merge` (two tables as `dual`, merge on),
`dual_pool` and `dual_pool_merge` beside plain `dual`, which stays off. The
rule gives these sizes (arithmetic, not results):

| Budget | Line L | Dual L + E | Pool P (slot bits) |
| --- | --- | --- | --- |
| `workloads-v2` x2 (6,400 bits) | 256 | 116 + 128 | 236 (27) |
| `workloads-v2` x1 (3,328 bits) | 128 | 56 + 64 | 116 (28) |
| `workloads-v2` x0.5 (1,728 bits) | 64 | 28 + 32 | 56 (29) |
| `workloads-v2` x0.25 (896 bits) | 32 | 12 + 16 | 28 (30) |
| Headline x1 (753,664 bits) | 32,768 | 15,072 + 11,408 | 22,832 (33) |

When every line is shared, the pool holds about 90% of line mode's entries at
the small sizes and 70% at the headline sizes, where 8 padding bits ride on
every line entry.

**Fixed-split control.** To tell the pool's gain from that of a better fixed
split, an experiment may set `dual_line_shares`, a list of whole percentages
from 1 to 99. Each p adds a mode `dual_line<p>`: plain dual mode (merge, pool
and bypass off) whose line table is the largest within floor(p * B / 100) bits
and whose region table is the largest within floor((100 - p) * B / 100).
`dual_line50` selects exactly `dual`'s tables. A share that leaves no set of
either table stops the experiment by the usual rule. For `workloads-v2`:

| Budget | 25%: L + E | 50% (`dual`): L + E | 75%: L + E |
| --- | --- | --- | --- |
| x2 | 56 + 192 | 116 + 128 | 184 + 56 |
| x1 | 28 + 96 | 56 + 64 | 92 + 28 |
| x0.5 | 12 + 48 | 28 + 32 | 44 + 12 |
| x0.25 | 4 + 24 | 12 + 16 | 20 + 4 |

At x0.125 a 25% share leaves no 4-way line set and a 75% share no region
set, so the control sweep stops at x0.25.

### Sectored region storage

Status: **accepted** in [0010](decisions/0010-sectored-region.md) and
implemented in `scripts/compare_modes.py`. A sectored region slot costs 1 valid + T'_R tag + R * (A + 1)
bits, a sharer mask and an M bit for each line and no region state:

```text
region, sectored: E * (1 + T'_R + R * (A + 1))
```

Every line of the region is paid for, in use or not. One-set entry sizes, in
bits:

| Sizes | Line | Region, coarse | Dual region | Region, sectored |
| --- | --- | --- | --- | --- |
| A = 2, R = 4 (`default.yml`) | 31 | 29 | 30 | 37 |
| A = 5, R = 16 (headline) | 34 | 30 | 42 | 119 |

`region-default.yml` with sectored entries is 4 * 37 = 148 bits, against 116
coarse.

At equal budget sectored gets the largest region table within B by the
selection rule above, with the base region table's ways, as coarse region
mode does ([below](#storage-budgets)). `compare_modes.py` runs it as mode
`region_sectored`, a region-mode configuration with `region_entry: sectored`;
plain `region` stays coarse. Report E, the achieved bits, and E * R as "lines
covered": the most lines the table can track, reached only when every line of
every tracked region is in use. The rule gives these sizes (arithmetic, not
results):

| Budget | Line L | Region E | Sectored E (lines covered) | Sectored entry bits |
| --- | --- | --- | --- | --- |
| `workloads-v2` x1 (3,328 bits) | 128 | 136 | 100 (400) | 33 |
| `workloads-v2` x0.125 (464 bits) | 16 | 16 | 12 (48) | 36 |
| `agents4-tiny` x1 (1,440 bits) | 48 | 48 | 32 (128) | 42 |
| Headline x1 (753,664 bits) | 32,768 | 39,664 | 6,784 (108,544) | 111 |

At the headline budget a line entry is 23 bits, so sectored tracks more
cached lines than line mode only where regions average five or more lines in
use at once; at `workloads-v2` x1 (26-bit line entries) the break-even is two
of four.

### Storage budgets

`scripts/compare_modes.py` compares the directory modes at equal storage. A
budget factor f (any positive number) sets line mode's table size from the
lines all caches hold together:

```text
L = f * (cpu_agents * cpu_cache_lines + (A - cpu_agents) * accel_cache_lines)
```

rounded down to whole sets of the base line table (to a whole entry if it is
fully associative); f is read as the decimal it is written as, so 0.3 * 10 is
exactly 3. At f = 1 the line table has one entry per cached line, whatever the
agent count and cache sizes; a fully associative table can then track every
cached line at once, while a set-associative one can still replace entries
when more cached lines map to one set than it has ways. The budget B is line mode's tracking_bits at that L. Region
mode gets the largest table within B, and dual mode the largest line table and
the largest region table within B/2 each, by the selection rule above (the pool
and the fixed splits: [dual variant storage](#dual-variant-storage)). A budget
that leaves less than one set of some table (L below one line-table set, or
no set of a region table or dual half that fits) stops the experiment before
any run, naming the budget and mode. Software mode has no directory, so no
budget applies to it.

## Comparison summaries

`scripts/compare_modes.py` keeps every run's counters in raw.csv and
summarizes them per workload, mode, read grant and budget: the median, min and
max over seeds of each count per 1,000 READ and WRITE records, and each
median's ratio to line mode at the same grant and budget.

- Coherence-caused misses are the [miss causes](#miss-causes) another agent or
  the directory caused: data causes `coherence`, `false_invalidation`,
  `directory_replacement`, `split_replacement` and `software`, and permission
  causes `coherence`, `collateral_downgrade`, `sharer_present` and
  `region_sharer`. Excluded are `cold`, the agent's own `cache_replacement`,
  and `shared_grant`, which follows from the requester's own read being
  granted S with no other agent registered (the `read_grant` choice), not from
  any other agent. They are the misses that sharing, a coarser granularity or
  software maintenance caused, which a better directory, a finer granularity
  or no software maintenance could avoid.
- The smallest sufficient budget, per workload, directory mode and read grant,
  is the smallest budget from which every larger budget keeps the median
  coherence-caused misses within (1 + t) times those at the largest budget,
  with t the experiment's `sufficient_threshold` (default 0.05). A budget with
  fewer misses than the largest passes too. Requiring every larger budget to
  pass keeps a lucky small budget below a failing one from counting. With 0
  coherence-caused misses at the largest budget, only budgets with 0 pass. A
  mode with a budget missing (all its runs failed) or run with fewer seeds
  than the experiment's has no answer; summary.csv's
  `smallest_sufficient_incomplete` names those budgets. The budget says where
  a mode's own misses stop falling, not how it compares with another mode, so
  summary.md shows each mode's misses at its largest budget next to line
  mode's. The method is adapted from Zebchuk et al., MICRO 2013 (MGD, sections
  5.2 and 5.3), with coherence-caused misses as the measure and the
  every-larger-budget condition added.
- Bypass-eligible lookups and their share of demand lookups are reported as
  an upper bound, with the limits [above](#bypass-eligible-lookups).
  Owner-region lookups and their share sit next to them, as the owner-bypass
  input [above](#owner-region-lookups).
- Software mode runs once per workload and seed, since neither a budget nor
  the read grant applies. Its group has a blank budget and grant and no ratio
  to line mode in summary.csv; summary.md shows it once per workload with its
  ratios to line mode at each grant and budget. Software caches have no
  permission states, so they have no permission misses, and the data-miss
  ratio compares data misses only. Workloads whose traces lack the handoffs
  software mode needs (`random`) get no software run.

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
Report driver gaps (each issue minus the previous record's completion)
separately, and omit an operation type with no records rather than report zeros.
A functional model leaves cycle fields absent;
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
scan/synchronization assumptions. No coefficient is measured: the values in
`configs/experiments/latency-coefficients.yml` are labeled assumptions with a
sweep. Do not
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
Label real traces (`synthetic: false`) separately from synthetic ones,
as a traced CPU program whose accelerator phases are either the CPU running the
kernel (not accelerator dataflow) or, for `<program>_scalesim` traces,
SCALE-Sim's modeled DRAM traffic for the same GEMM (a simulated accelerator,
not a traced one); their write values are seeded, and only accesses to the
program's declared buffers are kept
([real traces](../workloads/real/README.md)).
