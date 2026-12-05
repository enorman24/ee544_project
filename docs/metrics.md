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
The [probe filter counters](#probe-filter-counters) and
[storage](#probe-filter-storage) are accepted in
[0012](decisions/0012-probe-filters.md) and implemented: the counters in the
model only, the storage in `scripts/compare_modes.py`. The
[region buffer counters](#region-buffer-counters) and
[storage](#region-buffer-storage) are accepted in
[0011](decisions/0011-region-buffer.md) and implemented the same way. The
[region fill counters](#region-fill-counters) are accepted in
[0014](decisions/0014-region-fill.md) for coarse region mode and in
[0020](decisions/0020-dual-region-fill.md) for dual mode, and implemented in
the model only.
The [non-inclusive filter counters](#non-inclusive-filter-counters) and
[storage](#non-inclusive-filter-storage) are accepted in
[0013](decisions/0013-non-inclusive.md) and implemented the same way. The RTL
runs the region buffer, the resync, the recently-split filter and the
non-inclusive filter, counting none of their counters; the bypassed-line filter
and the region fill stay model only.
The [table searches](#table-searches), [warm-up](#warm-up), [oracle counters](#oracle-counters), and the
[time series and event log](#time-series-and-event-log) are accepted and
implemented in the model and scripts. The directory energy of the
[area and energy estimate](#area-and-energy-estimate), the latency
estimate's pricing of misses that skip the directory and of the region fill,
and the run details of [saved RTL results](#saved-rtl-results) (`make
rtl-run`) are implemented in the scripts. The winner rule of the
[comparison summaries](#comparison-summaries) is not implemented: it is
provisional and deferred (see its bullet). The hybrid oracle is implemented
only per window over line, region and dual mode, with the
[mode switch counters](#mode-switch-counters)
([0025](decisions/0025-mode-switching.md)), in the model and scripts. The RTL
counts none of them.
The counters and storage of the [hashed pool index](#hashed-pool-index-counters),
the [skewed pool](#skewed-pool-counters)
([0022](decisions/0022-skewed-pool.md)),
the [region victim probe](#region-victim-probe-counters) and the
[region victim choice](#region-victim-choice-counters)
([0015](decisions/0015-hashed-pool-index.md),
[0016](decisions/0016-region-victim-invalidate.md),
[0019](decisions/0019-region-victim-choice.md)), and of
[broadcast mode](#broadcast-mode-counters)
([0018](decisions/0018-broadcast-mode.md)) with its summary rows, are
implemented in the model and scripts, as are the `--shared-trace` run
details, the comparison summaries' conflict-free reference, storage units,
decider table, lookups removed, paired intervals and modeled cycles, and the
[directory busyness estimate](#latency-and-software-maintenance). So are the
counters and storage of [untracked accelerators](#untracked-accelerator-counters)
([0017](decisions/0017-accelerator-coherence.md)) and the
[occupancy, allocation and requester-role counters](#occupancy-allocation-and-requester-role-counters).
The RTL counts none of them.
Remaining counters and reporting rules are proposed; see the
[approved model plan](plans/2026-10-25-line-model.md) for the acceptance scope.
The [trace walkthrough](../workloads/tests/README.md) gives expected values
calculated by hand, not measurements.

## Measurement interval and run details

Start after cold reset, immediately before issuing the first trace record (with
[warm-up](#warm-up), the first record after the warm-up window). Stop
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

### Warm-up

`warmup_records` N (default 0, off) leaves the first N records (seq 0 to
N - 1) out of every counter, so a comparison can skip the cold start. It is a
`model_runner` flag (`--warmup-records N`), a `scripts/run_model.py` flag of the
same name, and an optional key of `compare_modes.py` experiments, passed to
every run. It is not a configuration field: configurations and RTL results do
not change. N must be below the trace's record count; otherwise the runner
reports an input error before replay.

- The model replays and checks every record as usual (the scoreboard, and the
  full check at `full_check_every`). Only counting waits: every counter in
  `counters` and `model_only_counters` counts only events of records N onward.
  Records run one at a time and every message of a record is accepted before
  the next record issues, so each message and its traffic fall wholly inside
  or outside the window.
- Model state that counters read keeps running through the window: each
  agent's latest change per line for the [miss causes](#miss-causes), the
  stale-owner marks behind `bypass_stale_probes`, and the unused-fill marks
  behind `unused_prefetched_lines`: a line filled during the window and removed
  unused after it counts. A miss after the window on a
  line the agent held during it gets that line's real latest change, never
  `cold`.
- The peaks (`peak_line_entries_live`, `peak_region_entries_live`,
  `pool_peak_entries_live`, and the non-inclusive filter's
  `peak_hidden_copies`) are maximums over the measured records, starting
  from the entries (or hidden copies) live at the end of the window: those the
  warm-up left live count. Evictions count only entries replaced during measured records.
- The result holds a `warmup` object after `completed_records`, which still
  counts every record: `records` (N), then `read_ops`, `write_ops` and
  `handoff_ops`, the window's operations. Every key is present in every run
  and is 0 with N = 0. `measurement_scope` stays `diagnostics_v4`.
- Per-1,000-record figures divide by the measured READ and WRITE records,
  `read_ops` + `write_ops`. Every run of one experiment uses its one N;
  raw.csv has a `warmup_records` column, and summary.md states N. A saved
  result or raw.csv without the field was run with N = 0.
- The [time series and event log](#time-series-and-event-log) ignore the
  window: both cover every record from seq 0.

## Model result format v1

`model_runner` prints a JSON object: `schema_version` 1, `status` `success`,
`backend` `model`, `mode` `line`, `region`, `dual`, `software`, or `broadcast`, `measurement_scope`
`diagnostics_v4`, `completed_records` (every record, warm-up included), `warmup`
(the [warm-up](#warm-up) object), `configuration` (all 44 effective
fields of the [configuration](configuration.md#fields), in that table's order,
including the same mode), and `counters`: the shared integer counters listed
above, then the `diagnostics_v4` additions below, one set for every mode.
`invalidated_lines` and `dirty_writeback_lines` remain nested by cause:
`coherence`, `cache_replacement`, `directory_replacement`, `split_replacement`,
and, in `diagnostics_v4` only, `software` (0 in hardware modes, except for
the software-range lines of `range_policy: trace`). After
`counters` comes `model_only_counters`, which is outside the measurement scope:
`data_miss_causes` and `permission_miss_causes`, each an object of causes in
the order [below](#model-only-counters), then `bypass_eligible_lookups`,
`owner_region_lookups`, the [`bypass` object](#owner-bypass-counters), the
[`dual_variant` object](#dual-variant-counters), the
`directory_line_probes` and `directory_region_probes` objects of the
[table searches](#table-searches),
[`unused_prefetched_lines`](#region-fill-counters), the
[`hidden_filter` object](#non-inclusive-filter-counters), the three
[untracked accelerator counters](#untracked-accelerator-counters)
(`uncached_reads`, `uncached_writes`, `self_invalidated_lines`), and the two
[oracle counters](#oracle-counters) (`oracle_line_private_misses`,
`oracle_region_private_misses`), then the
[occupancy, allocation and requester-role counters](#occupancy-allocation-and-requester-role-counters),
the [accelerator link counters](#accelerator-link-counters), the
[region owner role counters](#region-owner-role-counters), then
[`region_victims_changed`](#region-victim-choice-counters), then
[`by_declared_policy`](#range-policy-counters), then
[`pool_walk`](#skewed-pool-counters), then
[`mode_switch`](#mode-switch-counters).
With
`--cxl-traffic`, a top-level [`cxl_traffic`](#modeled-cxlcache-traffic)
object follows. No cycle or latency fields and no memory dump.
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
  ProbeDone, FwdData, Commit, CommitAck, MemRead, MemWrite, MemData, MemAck,
  ReadNC, WriteNC, DataNC, AckNC.
  Each holds one object per cause (`coherence`, `cache_replacement`,
  `directory_replacement`, `split_replacement`, `software`, `prefetch`), and each of those
  holds `messages`, `control_bytes`, `payload_bytes`, and `logical_bytes`.
- `traffic_by_link`: the same four counts for each link class, summed over
  causes: `cache_to_directory`, `directory_to_cache`, `cache_to_cache`
  (FwdData only), `directory_to_memory`, and `memory_to_directory`.

Counting follows [Traffic](#traffic-data-movement-and-invalidation). Every
entry is present in every run. `forwarded_lines`, the FwdData row and
`cache_to_cache` are 0 unless `dirty_transfer` is `forward`;
`permission_only_grants` and the Upgrade row are 0 unless `upgrade_grant` is
`permission`; `silent_evictions` is 0 unless `clean_eviction` is `silent` or
the mode is [`broadcast`](#broadcast-mode-counters), which drops every clean
victim. Under `notify` every probe target holds a line of the unit, so
`empty_probe_targets` is 0 too, except with the
[owner bypass](#owner-bypass-counters) or the
[non-inclusive filter](#non-inclusive-filter-counters), whose searches probe
every other agent, and in broadcast mode, whose every demand does. The `software` cause is
nonzero only in software mode, where every message has it, and for the
software-range lines of `range_policy: trace` ([range policy counters](#range-policy-counters)), and the `prefetch`
cause only with the [region fill](#region-fill-counters). The ReadNC, WriteNC,
DataNC and AckNC entries are 0 unless `accel_coherence` is `uncached` or
`self_invalidate` in a hardware mode, or `range_policy: trace` applies an
uncached range
([untracked accelerator counters](#untracked-accelerator-counters)); RTL
results carry them as 0, and `measurement_scope` stays `diagnostics_v4`.

RTL results (decision 0003, the DPI adapter's `dgc_finish`) use
the same object with `backend` `rtl` and without `warmup` and
`model_only_counters`. After
`counters` they add an `rtl` object:
`fairness_bound_cycles` (the protocol's F), `watchdog_cycles` and
`simulation_seed`. Their `measurement_scope` is `diagnostics_v4`, and every
counter must equal the model's for the same run, record by record. The RTL
counts each message by opcode and cause at its accepted handshake; the DPI
derives the byte counts and link totals from those message counts with the
byte rule below. FwdData crosses no directory port, so the RTL counts it, and
`forwarded_lines`, at each cache's FwdData handshake, and
`permission_only_grants` at each GrantM handshake without data, which the byte
rule then counts with no payload. The RTL subset has no
software or prefetch cause, so those entries are 0 (`silent_evictions` and
`empty_probe_targets` are counted).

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
gets no object, never zeros. A model run never writes these fields and no
comparison with the model reads them; the modeled estimate is not a result
field. `make rtl-run` saves an RTL result with its run details
([saved RTL results](#saved-rtl-results)).

`scripts/run_model.py` saves that object as `result.json`, adding `provenance`
(schema_version 1): run_id, UTC run time, invocation and runner argv, Python
version; original paths, captured names, SHA-256 and sizes of config, trace,
binary and build manifest (with `--shared-binary`, which `make compare` uses
to keep one copy per experiment, the binary's captured name is that shared
copy's path; with `--shared-trace`, which `make compare` also passes, the
trace is hashed and read in place: its `captured_path` is the original's
absolute path and the run directory holds no `input.trace` copy, so the run
cannot be repeated from its own directory once the compare work directory's
`traces/` is deleted, though the SHA-256 still identifies the trace); the full build manifest (per-file and aggregate input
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
  counters plus the `warmup` object's (all of a run's records).

Mode and capacities may differ, since one trace replays in every mode. The
parameters and source hashes are recorded as given, not re-derived. Failed
runs write `failure.json` with stage, message, and the same run details instead;
it is never a plot input.

### Saved RTL results

`make rtl-run` replays one trace and configuration in the RTL, as one
`make sim` case under the lock, and saves its result as `result.json` in its
own run directory, `runs/rtl-run/<name>/` (`RTL_RUN_ROOT` overrides the root, so
the history survives `make clean`; an existing directory is replaced only with
`RTL_RUN_REPLACE=1`). The result is the RTL object above; its
`provenance` (schema_version 1) holds the
[run details](#measurement-interval-and-run-details) as a model run's does:

- The same as `run_model.py`: run_id, UTC run time, invocation (with its Make
  variables, `SEED` among them), Python version; the original paths, captured
  names, SHA-256 and sizes of the configuration and trace; `config_seed`; and
  `trace_generator`, with the same `--trace-manifest` checks. The RTL's
  counters equal the model's, so the record counts check them unchanged.
- In place of the runner binary and its build manifest: the simulator
  executable's SHA-256 and size, the VCS version, the compile and elaboration
  flags as passed, and a per-file and aggregate SHA-256 of every input of the
  simulation build, including the generated configuration package and the
  model sources the DPI adapter links, with the Git commit and worktree flag.
- No `full_check_every`: the testbench compares every cache slot, directory
  entry and counter with the model after every record. No warm-up, time
  series or event log: they are model only.
- The `rtl` object already holds `simulation_seed`, F and the watchdog, and
  the measured latency fields, which depend on the seed.

A run is a success only when the simulation log reports `DGC_RESULT: PASS`
and `dgc_finish` wrote the result. Any failure writes `failure.json` with
stage, message and the same run details instead, keeps the simulation log,
and is never a plot input.

### Time series and event log

Two optional model outputs, for the per-phase analysis and the viewer. Neither
changes `result.json` or any counter, and the RTL writes neither.
`run_model.py` records both settings in `provenance`: `timeseries_every` (0
when off) and `event_log` (true or false).

**Time series.** `model_runner --timeseries-every N --timeseries PATH` (both
or neither; N positive) writes a CSV file. `run_model.py --timeseries-every N`
saves it as `timeseries.csv` beside `result.json`, and the experiment key
`timeseries_every` (default 0, off) does so for every run of an experiment.
The records are cut into windows of N consecutive records from seq 0; the last
window may be shorter. Runs of one trace with the same N therefore have the
same windows in every mode, and a phase in a comparison is a window. The file
has one header row, then one row per window, comma separated, every value a
decimal integer, in this column order:

| Column | Value for the window |
| --- | --- |
| window | Index from 0 |
| first_seq, last_seq | seq of its first and last record |
| read_ops, write_ops, handoff_ops | Operations completed |
| cache_data_misses, cache_permission_misses | As the counters |
| directory_demand_lookups, directory_release_lookups | As the counters |
| directory_line_probes, directory_region_probes | [Table searches](#table-searches), the three classes summed |
| split_line_allocations | As the counter |
| line_directory_evictions, region_directory_evictions | As the counters |
| probe_messages | ProbeS and ProbeI messages, every cause |
| messages, logical_bytes | Totals over `traffic_by_link` |
| line_entries_live, region_entries_live | Valid published entries of each type after its last record (in the pool, by type) |

Each count is the increment its counter gets from the window's records,
whatever the warm-up, so a column summed over all windows equals that counter
of the same run without warm-up. The two live columns are levels, not sums.

**Event log.** `model_runner --event-log PATH` writes JSON lines, and
`run_model.py --event-log` saves them as `events.jsonl` beside `result.json`.
The runner refuses the log, as an input error before replay, for a trace of
more than 50,000 records. The file has one line per record in seq order, a
JSON object with these keys in this order:

- `seq`, `agent`, `op` (`READ`, `WRITE` or `HANDOFF`), and `address`, the
  record's byte address. Every address in the log is a JSON integer.
- `outcome`: `hit`, `data_miss`, `permission_miss`, `none` for a HANDOFF, or
  `uncached` for an accelerator READ or WRITE that is neither a hit nor a miss
  ([untracked accelerator counters](#untracked-accelerator-counters)).
- `miss_cause`: the record's [miss cause](#miss-causes) key, or null.
- `messages`: every message of the record, in the order the model accepts
  them. Each is an object: `opcode` (a `traffic_by_opcode` key); `source` and
  `destination`, numbered as in the byte encoding (agent a is a, the directory
  A, memory A + 1); `address`, the line or region base the message names;
  `scope` (`line` or `region`); `cause` (a traffic cause); `payload_bytes`
  (0, B, or a WriteNC's size); `transaction`, [requester, ID], or null for a message outside a
  transaction; and `flags`, a list, empty when none applies, of `grant` (a
  GrantM's bypass grant bit), `revoke` (a probe's revoke bit), `sweep` (a
  masked REGION ProbeI), `forwarded` (a ProbeDone's forwarded bit), `dirty`
  (a FwdData's dirty flag), `empty` (a ProbeDone counted in
  `empty_probe_targets`), `held_mask` (a ProbeDone that carries the
  resync's [held mask](protocol.md#held-mask)), `held` (the
  [non-inclusive](protocol.md#search) held bit of a GetM, or of a search's
  ProbeDone, or the held bit of a [broadcast-mode](protocol.md#broadcast-mode)
  ProbeDone), `last_line` (a release's last-line bit), `exclusion_mask` (a
  dual GrantM that carries the [region fill](#region-fill-counters)'s
  exclusion mask) and `fill_mask` (a Commit that carries its fill mask). Endpoints
  are the real ones: a bypass, region fill, software-mode or software-range MemRead goes from
  the agent to memory, and its MemData back, although traffic counts them on
  `directory_to_memory` and `memory_to_directory`.
- `entries`: each directory slot whose published contents the record changed,
  found by comparing the directory before and after the record, in table order
  (line, then region) and slot order. Each is an object: `table` (`line`,
  `region`, or `pool` for the shared pool); `slot` (set * ways + way, or in a
  [skewed pool](#skewed-pool-counters) row * ways + way); and
  `entry`, the slot's contents after the record, or null for an invalid slot.
  A line entry or coarse region entry is `{"type", "base", "state", "mask"}`,
  with `state` `U`, `S` or `M` and bit a of `mask` for agent a. A dual region
  entry is `{"type", "base", "owner", "presence", "bypass"}`, with bit j of
  `presence` for line j of the region in address order and `bypass` `none`,
  `granted` or `revoked`. A sectored entry is `{"type", "base", "lines"}`, with
  R objects `{"mask", "m"}` in address order. `type` is `line` or `region`.
  Replacement state is not logged.

Every table is empty at cold reset, so the entries of each slot at any record
follow from these changes and the configuration in `result.json`. An option
that adds a message flag or entry field names it in its decision record.

## Operations and lookups

| Counter | Increment boundary |
| --- | --- |
| read_ops / write_ops / handoff_ops | Once per completed trace operation of that kind |
| cache_read_hits / cache_write_hits | Read in S/M or write in M at initial issue; software hit in any valid line, in software mode or of a software-range line ([range policies](protocol.md#software-range-lines)); under `accel_coherence: self_invalidate`, an untracked accelerator READ that finds its line valid (an untracked accelerator WRITE is never a hit) |
| cache_data_misses | READ/WRITE initially finds target I (in software mode or for a software-range line, no valid copy), regardless of later retries/stalls; never an untracked accelerator access under `uncached` or an untracked accelerator WRITE under `self_invalidate` ([untracked accelerator counters](#untracked-accelerator-counters)) |
| cache_permission_misses | Hardware WRITE initially finds S; separate from data misses |
| directory_demand_lookups | Once per accepted GetS/GetM/Upgrade, including one that triggers a split, and once per accepted ReadNC/WriteNC; 0 in broadcast mode |
| directory_release_lookups | Once per accepted PutS/PutM; 0 in broadcast mode, which keeps no table |

The model also counts each directory table's tag searches, outside the shared
counters ([table searches](#table-searches)).

Local cache hits cause no directory demand lookup, and no software-mode,
broadcast-mode or software-range access causes a directory lookup. Counter updates occur on accepted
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
ProbeData, FwdData, MemWrite, MemData, and DataNC. A WriteNC instead carries
its record's size (1, 2, 4 or 8 bytes) as payload, and its header is the
common header plus a 2-bit size code, rounded up together:
ceil((72 + 2 * ceil(log2(A + 2))) / 8) bytes, which is 10 for A up to 14 and
11 for A = 15 and 16; its address field holds the write's byte address. For every A from 2 to 16 the common header
is 74 to 80 bits, so 10 bytes. Forwarding's three new fields fit in header
space those messages leave unused, so they add no bits: ProbeDone's forwarded
bit and FwdData's dirty flag are encoded in the opcode field, which has 13 of
its 32 values free (traffic still counts them as ProbeDone and FwdData), and a
demand probe's requester is carried in the probe's source field, which would
otherwise always name the directory. A demand probe's address field carries the
target line ([protocol](protocol.md#direct-forwarding)).
ReadNC, WriteNC, DataNC and AckNC take four free opcode values, so the common
header is unchanged. Of the 13 free values, forwarding uses two, the owner
bypass's grant and revoke bits three, the non-inclusive held bits two (the
ProbeDone one also carries broadcast mode's held bit), and these four
opcodes four, and the dual [region fill](#region-fill-counters)'s GrantM with
an exclusion mask one, leaving one.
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
`split_replacement`, and `software`, and in traffic counts also `prefetch`,
the [region fill](#region-fill-counters)'s reads. In hardware modes each transfer has one
primary cause, and responses inherit their initiating transaction/probe's
cause. In software mode every message has cause `software`, because a software
cache sends only memory requests, which belong to no coherence transaction;
an accelerator's direct memory reads and writes under `accel_coherence:
uncached` have it too, and so does every message of a software-range line
under `range_policy: trace` (its fill, its dirty victim's write and HANDOFF
flushes), in any mode. In a hardware mode, a ReadNC or WriteNC, its
DataNC or AckNC, and the probes, writebacks and memory messages of its
transaction have cause `coherence`.
Its line counters still name the reason: a replaced line counts under
`cache_replacement` in `invalidated_lines` and `dirty_writeback_lines`, and
HANDOFF maintenance under `software`. Traffic from a
line-table victim evicted to make room for a split (or a non-inclusive
hidden-line allocation) is split_replacement, even
though it uses the ordinary eviction mechanism; region-table victims are
directory_replacement, and so is a line-table victim of a CPU's "Neither" row
under [accelerator-owned regions](protocol.md#accelerator-owned-regions). In dual mode's shared pool a victim of either type takes
the cause of the allocation instead ([dual variant counters](#dual-variant-counters)).
A [mode switch](#mode-switch-counters)'s recall has cause `directory_replacement`
too, in its messages and in both line counters; the `mode_switch` object counts its
share.

Count invalidated_lines.<cause> for each actual valid cache line changed to I,
not for empty probes or an already invalid line. A silent eviction counts
`invalidated_lines.cache_replacement` and `silent_evictions` and sends no
message. Coherence ProbeI differs from
ProbeS: a downgrade is not an invalidation. downgraded_lines counts every valid
line a ProbeS takes from M to S, clean or dirty. Expose downgraded_lines and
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

Status: implemented in the model and scripts (Joydeep, 69099bb); model only.

Pass `--cxl-traffic` to the standalone model runner or `scripts/run_model.py`.
The report models one CPU and one Type 1 accelerator sharing host DRAM.
It supports line and dual modes with 64-byte lines, memory-mediated dirty
transfers, data-bearing grants, and clean eviction notifications. The
runner and `compare_modes.py` reject anything else. The owner bypass is
rejected: a bypassed miss reads host memory without crossing the directory,
so this count would leave out a read that must cross the link. Region and
software modes are rejected too, as are broadcast mode, `range_policy:
trace` (a software-range fill reads memory without crossing the directory),
`accel_coherence`
other than `tracked`, and the region buffer, which runs only in region mode.
The region fill is rejected in dual mode (`region_fill: region`): a fill's
reads, like a bypassed miss, read host memory without crossing the directory.
It is inactive in line mode, so a line-mode configuration that sets the field
stays accepted. Like every counter, the report starts after
the [warm-up](#warm-up).

The optional top-level `cxl_traffic` object records `home`, the placement
of the directory and memory, then logical `events_by_opcode` by cause and
data payload bytes in each direction. `--cxl-home host|device` picks the
placement; it defaults to `host`, and without `--cxl-traffic`, or with
another value, it is a usage error (exit 2). Both placements accept and
reject the same runs, with the same messages.

- **`host`** (CXL.cache): the directory and memory are on the CPU's side.
  A cache-directory event crosses the link when its cache participant is
  the accelerator. For example, a CPU read can trigger a remote snoop if
  the accelerator holds the line. Host-local snoops, host DRAM operations,
  and internal commit messages contribute zero link traffic.
  `host_to_device_payload_bytes` is data the accelerator's cache receives,
  `device_to_host_payload_bytes` data it sends.
- **`device`** (CXL.mem with back-invalidation, HDM-DB-like, the placement
  CtXnL and C3 study): the directory (snoop filter) and memory are on the
  device. A cache-directory event crosses the link when its cache
  participant is the CPU; device-local snoops, device-memory operations and
  commit messages contribute zero. `host_to_device_payload_bytes` is data
  the CPU's cache sends (its PutM, ProbeData), `device_to_host_payload_bytes`
  data it receives (its grants with data).

Every cache-directory event has exactly one cache participant, so for each
opcode and cause in `events_by_opcode` the two placements' counts sum to the
run's `traffic_by_opcode` messages. (A FwdData has two; `dirty_transfer:
forward` is rejected.) The report counts the project's logical coherence
events and data bytes. CXL framing, wire overhead, and timing are outside
this measurement, and the serial model cannot produce CXL.mem's BIConflict
race, so `device` counts logical events only.

The comparison reports demand requests (`GetS`, `GetM`), snoops
(`ProbeS`, `ProbeI`), the subset of snoops due to directory or split
replacement, and payload bytes in both directions per 1,000 reads and
writes, all of them the events that cross the link: the accelerator's
under `host`, the CPU's under `device`. The accelerator's releases (`PutS`,
`PutM`) are CXL device-to-host requests too, but are not in "requests";
releases are outside "requests" under `device` as well. The raw CSV
includes them, with every count by opcode and cause. The experiment key
`cxl_home` (`host`, the default, or `device`; only with `cxl_traffic: true`)
sets the placement for every run of the experiment; a second experiment
file gives the other. raw.csv and summary.csv carry it as the text column
`cxl_home`. A summary of saved raw.csv files reads a file with the CXL
columns but no `cxl_home` as `host`, and files with both placements are an
input error.
Device-homed numbers are labeled "modeled CXL.cache/CXL.mem link events;
device-homed (HDM-DB-like) placement; logical events, no BIConflict race;
model-only", plus "synthetic" where the workload is; set beside CtXnL's or
C3's, they are cross-platform and say so.

## Split and capacity work

| Counter | Definition |
| --- | --- |
| split_line_allocations | Line entries created by splits, counted at Commit |
| split_owner_transfers | Splits whose target's presence bit was set, so the owner was probed; the rest are first uses of an unshared line, or with the [non-inclusive filter](#non-inclusive-filter-counters) splits that search. With `clean_eviction: silent` the bit may be stale; it still counts, because split counters follow directory state |
| line_directory_evictions / region_directory_evictions | Reused valid directory entries in that table |
| peak_line_entries_live / peak_region_entries_live | Maximum valid published entries in that table |

Line mode uses only the line table and region mode only the region table.
Each table has one eviction cause per mode, so per-table evictions also give
the cause: line-table victims are `split_replacement` in dual mode and
`directory_replacement` in line mode; region-table victims are
`directory_replacement`. Dual mode's shared pool has one table and both
causes ([dual variant counters](#dual-variant-counters)). With
[accelerator-owned regions](protocol.md#accelerator-owned-regions) the line
table has both causes too: `directory_replacement` for a victim of a CPU's
"Neither" row. Expose latency spent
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
line, region and dual mode all causes together sum to directory_demand_lookups (plus
`bypassed_misses` with the [owner bypass](#owner-bypass-counters) or the
[region buffer](#region-buffer-counters); with
[untracked accelerators](#untracked-accelerator-counters), less
`uncached_writes`, and under `uncached` less `uncached_reads` too; with
`range_policy: trace`, less `uncached_reads` and `uncached_writes`, plus
`by_declared_policy.software.cache_data_misses`, since a software-range miss
makes no lookup). Software
and broadcast mode have misses but no lookups. Unlike invalidated_lines, where false
invalidations are a subset of `coherence`, these causes are disjoint.

`data_miss_causes`, for a READ or WRITE that finds no valid copy:

| Cause | The line's latest change in the requester's cache |
| --- | --- |
| cold | None: the agent has not held the line since cold reset |
| cache_replacement | Its own cache replaced it, with a release or silently |
| coherence | A demand's ProbeI for that line invalidated it |
| false_invalidation | A coarse region-mode ProbeI for another line invalidated it (the false_invalidated_lines case) |
| directory_replacement | Replacing the entry that tracked it sent a ProbeI: a line- or region-mode entry, a dual region entry, or a dual line entry replaced for a CPU's "Neither" row under [accelerator-owned regions](protocol.md#accelerator-owned-regions) (in the shared pool, any entry a "Neither" row's allocation replaced) |
| split_replacement | Replacing a dual line entry to make room for a split or a [hidden-line allocation](protocol.md#non-inclusive-dual-rows) sent a ProbeI (in the shared pool, any entry such an allocation replaced) |
| software | A HANDOFF's software maintenance invalidated it: in software mode, or a software-range line under `range_policy: trace` |
| self_invalidation | A HANDOFF to it invalidated it: an accelerator under `accel_coherence: self_invalidate` ([untracked accelerators](protocol.md#untracked-accelerators)) |
| mode_switch | A [mode switch](protocol.md#mode-switching)'s recall invalidated it |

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
agent that dropped the line silently does not hold it. A
[non-inclusive search](protocol.md#search) finds no entry to go by, so with
`read_grant: exclusive` its fill is classified by its probes' answers:
`sharer_present` when some agent answered held, and as for an absent entry
otherwise. Under `shared` its S fill is `shared_grant`, as every S fill is.
Broadcast mode has no entry either and classifies its fills the same way, by
its probes' held answers. A self-invalidating accelerator has no permission
misses; its data misses are `cold`, `cache_replacement` or
`self_invalidation`, since no probe reaches its cache.

Edge cases:
- The most recent change wins. A line downgraded and later replaced by its own
  cache misses as `cache_replacement`.
- An invalidation or downgrade explains a miss only if the agent uses the line
  again. Without warm-up, each cause is therefore at most its invalidation or
  downgrade counter. With warm-up, a measured miss can take its cause from an
  invalidation or downgrade inside the window, which no counter counted, so a
  cause can exceed its counter.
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
  [lazy merge](#dual-variant-counters) or an
  [untracked accelerator](#untracked-accelerator-counters) the owner's write to
  its S copy under a set bit (a merged line, or one a ReadNC downgraded). A dual owner
  bypass needs conservative presence instead, which
  [owner-region lookups](#owner-region-lookups) measure. With the dual
  [region fill](#region-fill-counters) the count is decided for the demand
  alone; the bits its fill sets are not counted as a state change.
- Line mode and [sectored](#sectored-region-counters) region entries: 0 by
  definition. A line-mode agent holds permission only per line, and a region
  buffer tracks regions, of which line mode has none; a sectored entry grants
  no region permission. Software
  and broadcast mode: 0, since they make no lookups. A ReadNC or WriteNC is
  never eligible: the count takes only GetS, GetM and Upgrade.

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
the directory's replacement state. Line mode has no such buffer. Coarse region
mode's [region buffer](protocol.md#region-buffer) is this buffer, and dual
mode's [owner bypass](protocol.md#owner-bypass) is one with conservative
presence; the saving of each is `bypassed_misses`.

### Owner-region lookups

`owner_region_lookups` counts dual-mode demand lookups (GetS and GetM) that
find no line entry for the target and the requester's own region entry (the
"Region entry owned by a" row), whatever the target's presence bit says.
Allocating a new region entry does not count. An Upgrade finds a line entry,
so it counts only after a [lazy merge](#dual-variant-counters), or a ReadNC's
ProbeS ([untracked accelerators](#untracked-accelerator-counters)), has left
its S copy under a set bit. With the non-inclusive filter, a
[hidden-line allocation](protocol.md#non-inclusive-dual-rows) that finds the
requester's own region entry counts, an Upgrade's included. Line, region and
software mode count 0.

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
the model. The `bypass` object follows `owner_region_lookups` in
`model_only_counters`, with these keys in this order. Every key is present in
every run and is 0 outside dual mode or with `owner_bypass_entries: 0`, except
the two keys the [region buffer](#region-buffer-counters) counts. The
RTL runs the bypass but counts none of these, so nothing here is compared with the RTL.

| Counter | Counted at |
| --- | --- |
| bypassed_misses | Each data miss served by a bypass read, at its install |
| bypass_grants | Each GrantM sent with the grant bit, re-grants included |
| bypass_grants_refused | Each "Neither" allocation with bypass on that starts in none because a line entry tracks a line of the region |
| bypass_revocations | An object: `split` counts granted entries revoked by a split, at Commit; `region_replacement` counts granted victims swept |
| bypass_stale_probes | Each line-scope probe sent to the owner only because of the bypass: a split of a granted or revoked entry whose target's presence bit was clear, and each later probe of that line to the owner while it is registered only by such a split of a GetS that found it holding nothing, until its own demand for the line or a ProbeI ends that. Sweeps count in `bypass_sweep_probes` instead. With the [resync](protocol.md#resync-at-revocation) the split never leaves such a registration, and a [bypassed-line filter](protocol.md#bypassed-line-filter) skip sends no probe |
| bypass_sweep_probes | REGION-scope sweep ProbeIs, one per granted or revoked victim |
| bypass_unseen_releases | Accepted owner releases of a line whose presence bit was clear and no line entry tracks |
| bypass_table_evictions | Valid tags dropped from a full bypass-table set to install another |
| bypass_filter_skips | [Probe filters](#probe-filter-counters): each split of a revoked entry whose line entry starts in U because the owner's bypassed-line filter says the target is absent, at Commit |
| bypass_grants_filtered | Each "Neither" allocation whose line-table check passed and that starts in none because the recently-split filter hit |
| bypass_filter_clears | Each clear of an agent's bypassed-line filter because the agent no longer owns a granted or revoked entry, whether or not the filter held anything; reset is not counted |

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

### Probe filter counters

Status: **accepted** in [0012](decisions/0012-probe-filters.md) and implemented
in the model. The [probe filters](protocol.md#owner-bypass-probe-filters) add
the last three keys of the `bypass` object, model only like the rest. Each is
present in every run and is 0 unless its filter is active. The five fields
follow `region_fill` in results. With the filters on, the accepted counters
behave as follows:

- **Held-mask header.** A ProbeDone with a [held mask](protocol.md#held-mask)
  has the common header plus the R mask bits, rounded up to whole bytes
  together, as for the sweep: ceil((70 + 2 * ceil(log2(A + 2)) + R) / 8)
  bytes. That is 10 at A = 2, R = 4 and 12 at A = 5, R = 16. It still counts
  as ProbeDone. The RTL counts no held masks: the DPI takes them per cause
  from the model's ProbeDone events, as it does sweeps.
- **Stale and empty probes.** `bypass_stale_probes` and `empty_probe_targets`
  measure the resync and the bypassed-line filter.
  - With the resync, a revocation still sends its revoke probe, which counts
    as before when the target's bit was clear. The split then never leaves the
    owner registered for a line it does not hold, so neither the later stale
    probes nor the merged-line mark of the
    [dual variant counters](#dual-variant-counters) start.
  - A skip sends no probe and counts in neither.
  - A false positive counts as the probe does today.
- **Revocations and grants.**
  - `bypass_revocations.split` still counts each granted entry a split
    revokes, although with the resync it is published none.
  - A filtered allocation counts in `bypass_grants_filtered` only, not in
    `bypass_grants` or `bypass_grants_refused`.
  - An allocation that fails the line-table check counts in
    `bypass_grants_refused` whatever the filter says.
- **Miss causes.** These follow the directory state the GetS found.
  - With the resync the split's line entry still starts M, {owner}. So under
    `exclusive` b's S fill is `sharer_present` even when the owner held
    nothing.
  - A skip starts the line entry in U, so the fill is classified as for a U
    entry.
- **Unchanged.** `split_owner_transfers` is unchanged.
- **Table searches** ([table searches](#table-searches)).
  - The resync adds none: it updates entries the split already found.
  - A filter's tests and inserts access its own bit array and are not table
    searches.
  - The recently-split filter keeps the grant check's R `internal` line-table
    searches, made before its test.
  - An entry the resync frees can make later demands take "Neither", whose
    grant check searches as usual.

### Dual variant counters

Status: **accepted** in [0009](decisions/0009-mgd-dual-variant.md) and
emitted by the model. The `dual_variant` object follows `bypass` in
`model_only_counters`, with these keys in this order. Every key is present in every
run and is 0 outside dual mode or with its option off
([lazy merge, shared pool](protocol.md#dual-variant-lazy-merge-and-shared-pool)),
except `merged_line_upgrades`, which with `dual_merge: none` also counts the
owner's write to an S copy that a ReadNC left under a set bit
([untracked accelerators](#untracked-accelerator-counters)).
The RTL runs the shared pool and `dual_merge: lazy`, but these
counters stay model only, so nothing here is compared with the RTL. The
three configuration fields follow `region_entry` in results.

| Counter | Counted at |
| --- | --- |
| line_entry_merges | Each line-entry victim merged instead of probed, at Commit |
| unmerged_single_sharer_victims | With merge on, each line-entry victim whose mask names one agent and that does not merge because no published region entry of that agent covers its region: it is probed, or with the [non-inclusive filter](#non-inclusive-filter-counters) it may be hidden, and counts either way |
| merged_line_upgrades | Each GetM or Upgrade answered by the requester's own region entry while the requester holds the target in S |
| pool_peak_entries_live | With the pool, the maximum valid published slots of both types together, after each Commit: a split's new line entry and the region entry its Commit frees never count together |
| region_entries_evicted_by_splits | With the pool, each region-entry victim of a split's allocation |
| line_entries_evicted_by_region_allocations | With the pool, each line-entry victim of a "Neither" row's region allocation, merged or probed (not of a CPU's line allocation under [accelerator-owned regions](protocol.md#accelerator-owned-regions)) |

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
  the state on a merged bit ends when the region entry holding it is freed or
  replaced; otherwise a later split of a clear-bit line would count its one
  probe twice. A split of a merged line moves the mark onto the new line
  entry, and a mark on a line entry ends only by its own demand or a ProbeI:
  freeing or replacing the region entry does not end it. No other `bypass`
  counter is affected.

With the pool on:

- `line_directory_evictions` and `region_directory_evictions` count victims by
  entry type, and `peak_line_entries_live` and `peak_region_entries_live`
  count live entries by type; each peak can reach P.
  `pool_peak_entries_live` is the peak of their sum, not the sum of the peaks.
- Evictions no longer give the cause
  ([Split and capacity work](#split-and-capacity-work)). A victim's traffic,
  invalidations and writebacks take the cause of the allocation:
  `split_replacement` when a split or a hidden-line allocation needed the
  slot, `directory_replacement`
  when a "Neither" row's entry did (a region entry, or with
  [accelerator-owned regions](protocol.md#accelerator-owned-regions) a CPU's
  line entry), whatever the victim's type.
- The data-miss causes follow: `split_replacement` means a split's allocation
  replaced the entry that tracked the line (a line entry or a region entry),
  and `directory_replacement` means a "Neither" row's allocation did.
- With the owner bypass, a sweep takes the allocation's cause too, so it can
  be `split_replacement`. `bypass_sweep_probes` and
  `bypass_revocations.region_replacement` count swept victims whatever the
  cause.

### Sectored region counters

Status: **accepted** in [0010](decisions/0010-sectored-region.md) and
implemented in the model and RTL. [Sectored region entries](protocol.md#sectored-region-entries)
add no counter. The only new result key is the `region_entry` configuration
field, after `owner_bypass_ways`; `mode` stays `region`. With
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
  `owner_region_lookups` and the `bypass` object are 0: the region buffer is
  inactive with sectored entries.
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
except the two table peaks and the [table searches](#table-searches), which
line mode counts in the line table and sectored entries in the region table
([line equivalence](protocol.md#sectored-invariants)), and the entry counts
`line_entries_live_sum`, `region_entries_live_sum`, `line_entry_allocations`
and `region_entry_allocations`
([occupancy](#occupancy-allocation-and-requester-role-counters)), since a
sectored entry covers R lines.

### Table searches

Status: **accepted**, model only; implemented.
`directory_line_probes` and `directory_region_probes` are objects after
`dual_variant` in `model_only_counters`, each with `demand`, `release` and
`internal`, in that order. Every key is present in every run. The RTL does
not count them, and `measurement_scope` stays `diagnostics_v4`.

One search is one compare of a unit's tag against the ways of its set in the
named table (in a [skewed pool](protocol.md#skewed-pool), against its slot in
each way). In the [shared pool](protocol.md#shared-pool), a search for a line
entry counts in `directory_line_probes` and a search for a region entry in
`directory_region_probes`, although both read the one pool array. The class
is the work the search serves:

- `demand`: the lookup of an accepted GetS, GetM, Upgrade, ReadNC or WriteNC.
- `release`: the lookup of an accepted PutS or PutM.
- `internal`: every other search, made for a split, a replacement or an
  option's own check.

| Work | Line table | Region table |
| --- | --- | --- |
| Line-mode demand or release | 1 | 0 |
| Region-mode demand or release, coarse or sectored | 0 | 1 |
| Dual demand, with two tables or the pool | 1 | 1 |
| Dual release | 1 | 1 when no line entry tracks the line, else 0 |
| Dual split, a "Neither" allocation, a re-grant | 0 more: the demand's searches found everything they use | 0 more |
| Lazy merge check of a line-entry victim whose mask names one agent | 0 | 1 internal |
| Expansion of a candidate in a [skewed pool](#skewed-pool-counters)'s walk (it reads the candidate's slots in the other ways) | 1 internal when the candidate is a line entry | 1 internal when it is a region entry |
| Owner bypass grant check at a "Neither" allocation | R internal, all R whatever they find | 0 |
| Sweep of a revoked victim (its exclusion mask) | R internal | 0 |
| Sweep of a granted victim | 0: it has no line entries | 0 |
| Exclusion mask of a dual region row's GrantM with the [region fill](#region-fill-counters) | R internal, all R whatever they find; in the pool after the allocation's victim is removed | 0 |
| A miss served by the owner bypass or the region buffer | 0 | 0 |
| A ReadNC or WriteNC (demand) | 1 in line and dual mode | 1 in region and dual mode |
| Software mode, broadcast mode | 0 | 0 |

A dual demand searches the region table even when a line entry tracks the
target, because it touches the region entry it finds
([capacity and replacement](protocol.md#capacity-and-replacement)); a release
touches nothing, so its region search counts only when it is used. Not
searches: choosing a victim (it reads the indexed set's valid bits and
replacement state, and with the [region victim choice](#region-victim-choice-counters)
its region entries' bits), updating an entry already found (probe responses, Commit,
presence and mask changes, freeing), and allocating the chosen slot. A
victim's mask is read from its slot, so a merge check of a victim with two or
more sharers makes no search.

With every option off these follow from other counters: in line mode
`directory_line_probes` `demand` and `release` equal `directory_demand_lookups`
and `directory_release_lookups`, and every other key is 0; region mode is the
same in the region table. In dual mode both `demand` keys equal
`directory_demand_lookups`, line `release` equals `directory_release_lookups`,
and both `internal` keys are 0. With lazy merge, region `internal` equals
`line_entry_merges` + `unmerged_single_sharer_victims`. In a
[skewed pool](#skewed-pool-counters) with `skew_relocate`, the two `internal`
keys together also hold `pool_walk.expansions`: line `internal` + region
`internal` = `line_entry_merges` + `unmerged_single_sharer_victims` +
`pool_walk.expansions`.

Each later option's decision record says which searches it adds or removes,
by table and class. A search of a structure outside the two directory tables
(an agent's bypass table or region buffer, a probe filter) is not a table
search.

### Region buffer counters

Status: **accepted** in [0011](decisions/0011-region-buffer.md) and emitted by
the model only; the RTL runs the buffer but counts neither key, as for the
owner bypass. The [region buffer](protocol.md#region-buffer) reuses the
[`bypass` object](#owner-bypass-counters). In coarse region mode with the
buffer on, two of its keys count:

- `bypassed_misses`: each data miss served by a tag, at its install.
- `bypass_table_evictions`: each valid tag dropped from a full set to install
  another. An upgrade from S to M takes no way and evicts nothing.

Every other key is 0: there is no grant bit, no directory bypass state, no
revocation, no unseen release, no sweep and no probe filter.

Effects on the accepted counters, with the buffer on:

- A bypassed miss counts `cache_data_misses` and `memory_line_reads` but no
  `directory_demand_lookups`, so the miss causes sum to
  `directory_demand_lookups` + `bypassed_misses`. A bypass fill is the line's
  latest change, like a grant install.
- Its MemRead and MemData have cause `coherence`, count on
  `directory_to_memory` and `memory_to_directory`, and keep the common header,
  as the owner bypass's do. The MemRead uses a transaction ID of its requester.
- `bypass_eligible_lookups` counts only lookups that reach the directory: the
  eligible misses the buffer did not serve, because a tag was dropped for
  capacity. `owner_region_lookups` stays 0.
- A bypassed S fill gets its permission-miss cause at the bypass, as a GetS
  lookup of the target would from the directory state then: `shared_grant`
  under `read_grant: shared`; under `exclusive`, by the
  [rule above](#miss-causes): `shared_grant` when the mask names only the
  requester, `sharer_present` when another agent in the mask holds the
  target, `region_sharer` when none does.
- `empty_probe_targets` stays 0 under `notify`: a bypass fill only adds a line
  for an agent already in the mask, and no tag rule changes a registration.
  Under `silent` it counts as in plain region mode.
- `false_invalidated_lines` and `collateral_downgraded_lines` can rise: an
  agent holds more lines of a region when a coarse probe arrives.
- Neither a bypassed miss nor a tag install searches a directory table
  ([table searches](#table-searches)).

### Region fill counters

Status: **accepted** in [0014](decisions/0014-region-fill.md) for coarse
region mode and in [0020](decisions/0020-dual-region-fill.md) for dual mode,
and implemented in the model only. With `region_fill: region`
([region fill](protocol.md#region-fill)), in both modes except where a bullet
names one:

- **The `prefetch` cause.** A fill's MemRead and MemData have cause `prefetch`
  in `traffic_by_opcode`, the sixth cause, and count on `directory_to_memory`
  and `memory_to_directory`. The cause is present in every result and is 0
  unless the fill runs; RTL results carry it as 0, and `measurement_scope`
  stays `diagnostics_v4`. `invalidated_lines` and `dirty_writeback_lines` do
  not gain it: a fill invalidates and writes back nothing itself, and its
  victims' releases, invalidations and writebacks have cause
  `cache_replacement`, as any miss's victim's do. The filled lines are the
  `prefetch` MemRead messages; `memory_line_reads` includes them.
- **`unused_prefetched_lines`** counts filled lines that leave the cache
  before their first use. A fill install marks the line, and the first READ or
  WRITE record of its agent that finds it valid (a hit, or a permission miss
  on an S fill) clears the mark. A marked line counts once when it becomes
  invalid: by its own cache's replacement, with a release or silently, or by
  any ProbeI. A ProbeS keeps the mark, and so does region-mode promotion of a
  marked S line to M at another line's grant, which is not a use. Lines still marked when the trace ends
  count nowhere. It is present in every run and 0 unless the fill runs.
- **Unchanged:** `cache_data_misses`, the lookups and the miss-cause sums,
  since a fill is no miss. A fill install is the line's latest change for the
  [miss causes](#miss-causes), so a filled line its own cache replaces later
  misses as `cache_replacement`. An S fill line's permission-miss cause is
  decided as its demand's target's was, from the directory state at that
  lookup, with the fill line in the target's place.
- `silent_evictions` counts fill victims dropped silently.
  `empty_probe_targets` stays 0 under `notify`. In region mode
  `false_invalidated_lines` and `collateral_downgraded_lines` can rise with
  the extra lines held; dual mode sends no demand REGION probe, so both stay 0.
- **Table searches** ([table searches](#table-searches)): none in region
  mode. In dual mode each region row's GrantM costs R `internal` line-table
  searches for its exclusion mask, whatever they find. In the pool they come
  after the allocation's victim is removed. Each fill victim's release is a
  release lookup, as any release is.
- **Storage:** none. `compare_modes.py` runs two fill modes at their base
  modes' tables: `region_fill`, which is `region` with `region_fill: region`,
  and `dual_fill`, which is `dual` with it. Each is its base mode plus the
  fill, with neither the owner bypass nor the region buffer, so the pair is
  like for like; the dual owner bypass with the fill is not run (it is
  rejected). Both are model only, and synthetic on a generated workload.
- **Dual mode** ([dual region fill](protocol.md#dual-region-fill)):
  - **Mask bytes.** A region row's GrantM carries the exclusion mask and its
    Commit the fill mask, whether or not anything is filled. Each message has
    the common header plus the R mask bits, rounded up to whole bytes
    together, as for the sweep: ceil((70 + 2 * ceil(log2(A + 2)) + R) / 8)
    bytes. That is 10 at A = 2, R = 4, and 12 at A = 2, R = 16.
  - **Encoding.** The masked GrantM takes a free opcode value and still counts
    as GrantM. The Commit's mask is implied by its transaction.
  - **Causes.** Dual fills are M, so a filled line gets no permission-miss
    cause from its fill.
  - **More owner probes.** A filled line's presence bit is set, so another
    agent's first access to it is a split that probes the owner.
    `split_owner_transfers` rises, and so do `downgraded_lines` or
    `invalidated_lines.coherence`. A filled line lost that way before use
    counts in `unused_prefetched_lines`.
  - **Region victims.** They cover more lines, so the replacement causes'
    `invalidated_lines` and the `region_victim_cached_lines` shares rise.
  - **Lookups.** `owner_region_lookups` falls as the owner's first uses become
    hits. `bypass_eligible_lookups` is decided for the demand alone, as
    [defined](#bypass-eligible-lookups) for the dual fill.

### Non-inclusive filter counters

Status: **accepted** in [0013](decisions/0013-non-inclusive.md), model only;
implemented. A `hidden_filter` object follows `unused_prefetched_lines` in
`model_only_counters`, with these keys in
this order. Every key is present in every run and is 0 with
`hidden_filter_buckets: 0` or outside line and dual mode. Nothing here is
compared with the RTL, which runs the filter but counts none of these keys;
the DPI compares its counter array with the model's every record
([0003 section 10](decisions/0003-line-rtl-interface.md#10-non-inclusive-line-directory)).

| Counter | Counted at |
| --- | --- |
| hidden_victims | Each line-entry victim [hidden](protocol.md#hidden-copies-and-the-filter) instead of probed |
| hidden_victim_copies | The number of agents in each hidden victim's mask |
| hidden_overflow_victims | Each S line-entry victim probed because its counter had no room |
| hidden_releases | Each [hidden release](protocol.md#non-inclusive-releases) |
| hidden_searches | Each demand that [searched](protocol.md#search) |
| hidden_search_holders | Each search ProbeDone with its held bit set |
| hidden_requester_copies | Each search whose requester's own copy was hidden (an Upgrade, or a GetM with its held bit set) |
| hidden_empty_searches | Each search in which no agent held the target, the requester included: a false positive of the filter |
| hidden_line_allocations | Each dual [hidden-line allocation](protocol.md#non-inclusive-dual-rows): a search that is not a split |
| peak_hidden_copies | The largest sum of all counters after any record |

With `warmup_records` 0, after every record the sum of all counters equals
`hidden_victim_copies` - `hidden_releases` - `hidden_search_holders` -
`hidden_requester_copies`. With [warm-up](#warm-up) the keys count only the
measured records, so the sum is that difference plus the sum at the end of
the window.

Effects on the accepted counters, with the filter on:

- A hidden victim counts in `line_directory_evictions` and sends no message:
  no traffic, invalidation or writeback. Only probed victims count
  `invalidated_lines.directory_replacement` (line mode) or
  `split_replacement` (dual mode).
- Search probes are demand probes with cause `coherence`. A search ProbeI
  counts `invalidated_lines.coherence` for each holder; a search ProbeS finds
  only S copies, so it counts no downgrade and no ProbeData. A probe to an
  agent that does not hold the target counts `empty_probe_targets`.
- Each held bit uses one spare opcode value (GetM, ProbeDone), so every
  message keeps the common header and counts under its own opcode.
- A search is one `directory_demand_lookups`; a hidden release is one
  `directory_release_lookups`. In the [table searches](#table-searches),
  reading or updating a filter counter is not a table search: a search or a
  hidden release counts the table searches its demand or release already
  makes, and the victim choice counts none. The lazy merge check comes before
  the hide, so with lazy merge region `internal` still equals
  `line_entry_merges` + `unmerged_single_sharer_victims`, hidden victims
  included.
- `split_line_allocations` counts splits that search;
  `split_owner_transfers` does not, since their bit is clear.
- `owner_region_lookups` counts a hidden-line allocation that found the
  requester's own region entry. A search is never bypass-eligible: the
  target's bit is clear.
- Miss causes: a copy invalidated by a search ProbeI misses as `coherence`.
  With `read_grant: exclusive`, a GetS search that installs S because some
  agent answered held is `sharer_present`; with no holder it installs M.
  Under `shared` a search's S fill is `shared_grant`.

### Hashed pool index counters

Status: **accepted** in [0015](decisions/0015-hashed-pool-index.md);
implemented; model only. The [hashed pool index](protocol.md#pool-index) adds
no counter. Results gain the `dual_pool_index` field in `configuration`,
after `dual_pool_ways`. Every counter keeps its definition; a table search
still reads one set, the hashed one. Storage is unchanged
([dual variant storage](#dual-variant-storage)).

### Skewed pool counters

Status: **accepted** in [0022](decisions/0022-skewed-pool.md); implemented;
model only. Results gain no field: `skew` and `skew_relocate` are values of
`dual_pool_index`. One object, last in `model_only_counters`, is present in
every run, with these keys in this order:

| Counter | Counted at |
| --- | --- |
| pool_walk.free_slot | Each allocation in a [skewed pool](protocol.md#skewed-pool) that takes an invalid slot of its own, at Commit |
| pool_walk.free_slot_after_move | Each that takes an invalid slot found by expanding a candidate: one entry moves and nothing is evicted |
| pool_walk.victim | Each that replaces a victim in one of its own slots |
| pool_walk.victim_after_move | Each that replaces a victim found by expanding a candidate: one entry moves |
| pool_walk.expansions | Candidates expanded |

All five are 0 unless `skew` or `skew_relocate` is active; under `skew` the two
`_after_move` keys and `expansions` stay 0. With [warm-up](#warm-up) they count
measured records only. Relocations are `free_slot_after_move` +
`victim_after_move`, the evictions relocation avoided are `free_slot_after_move`,
and the victims chosen after a move are `victim_after_move`.

- **No other counter changes its definition.** Victims show in
  `line_directory_evictions` and `region_directory_evictions` by type, in the
  traffic, invalidations and writebacks of the allocation's cause, and in the
  misses. A move is not an eviction, a message or an invalidation.
- **Table searches:** each expansion is one `internal` search, in the table of
  the expanded entry's type ([table searches](#table-searches), which gives the
  identity the two `internal` keys then satisfy). The energy estimate charges it
  as one pool read; the latency estimate charges nothing for the walk.
- **Event log:** a move changes two slots, both listed in `entries`.
- **Storage:** none. The tags are the `hash` pool's at the same P, so
  tracking_bits are unchanged ([dual variant storage](#dual-variant-storage)).
  The stamps are replacement state, which is not counted (next item).
- **Labels.** Every result of a skewed pool states that:
  - the model is untimed, so relocation is free; MGD's 16-entry insertion queue
    and the walk's latency are the hardware cost not modeled;
  - the skewed pool replaces by exact least-recent touch, where the
    set-associative pools use `tree_plru`, so a comparison between them changes
    policy and structure together; no arm isolates the policy at W ways: the
    one-set arms compare the policies only at full associativity, so a
    `hash`-to-`skew` difference is not attributed to skew alone;
  - its replacement state is not counted. The model keeps exact least-recent
    order, which needs at least log2(P) bits per slot (15 of a 34-bit slot at
    DgD8way, 44% of the pool's tracking bits); MGD's 4-bit timestamp (11.8%) is
    a coarser policy that this model idealizes; the set-associative pools'
    `tree_plru` state is 2.6%;
  - MGD's per-region way split is left out, so each entry type may use all W
    ways, which gives each type twice MGD's ways and favors the pool; the energy
    estimate still charges two pool reads per demand;
  - line mode keeps a set-associative `modulo` table, with `tree_plru`, so a
    skewed mode's ratio to `line` changes grain, structure and policy together;
    its ratio to `dual_pool_merge_hash` is the structure and policy step.
- **Compare modes.** `compare_modes.py` runs `dual_pool_merge_skew` and
  `dual_pool_merge_skew_relocate`: `dual_pool_merge` with the value, at the
  `hash` pool's P, under its power-of-two rule and with a `tree_plru` base
  ([dual variant storage](#dual-variant-storage)). summary.md puts each beside
  `dual_pool_merge_hash`, with misses, directory evictions by type, `pool_walk`
  per 1,000 records, internal table searches, messages and the labels above. No
  column decides alone ([comparison discipline](#comparison-discipline)).

### Region victim probe counters

Status: **accepted** in [0016](decisions/0016-region-victim-invalidate.md);
implemented; model only. The
[region victim probe](protocol.md#dual-region-victim-probe) adds no counter.
Results gain the `region_victim_probe` field after `dual_pool_index`. With
`region`:

- Each region victim sends one ProbeI and gets one ProbeDone, where
  `per_line` sends one of each per set presence bit. So the `traffic_by_opcode`
  ProbeI and ProbeDone counts of the victim's cause fall: `directory_replacement`
  with two tables, the allocation's cause in the pool
  ([dual variant counters](#dual-variant-counters)). ProbeData, MemWrite,
  MemAck, `invalidated_lines`, `dirty_writeback_lines`, the miss causes and the
  misses are unchanged. A total-miss comparison cannot see this option; it is
  reported by messages and bytes.
- The ProbeI's header is the common header plus the R mask bits, rounded up
  together, as for the [sweep](#owner-bypass-counters):
  ceil((70 + 2 * ceil(log2(A + 2)) + R) / 8) bytes. Its ProbeData and
  ProbeDone keep the common header.
- `empty_probe_targets` uses the unmasked lines as the probe's scope. Under
  `notify` the owner holds every present line, so it stays 0; under `silent`
  a victim whose owner dropped every present line counts 1, where `per_line`
  counts 1 per stale bit.
- `false_invalidated_lines` stays 0: this is a replacement probe. The `bypass`
  object stays 0 (`bypass_sweep_probes` included), since the owner bypass is
  off.
- [Table searches](#table-searches): none added; the mask comes from the
  victim's presence bits.
- The event log flags the probe `sweep` (a masked REGION ProbeI).
- Storage: none. `compare_modes.py` runs modes `dual_region_probe` (`dual`
  with `region_victim_probe: region`), `dual_pool_region_probe` (`dual_pool`
  with it) and `dual_pool_merge_region_probe` (`dual_pool_merge` with it),
  each at its base mode's tables. summary.md puts each beside its base mode
  with misses, directory evictions, messages, logical bytes and empty probes.

### Region victim choice counters

Status: **accepted** in [0019](decisions/0019-region-victim-choice.md);
implemented; model only. Results gain the `region_victim_choice` field in
`configuration`, after `region_victim_probe`, and one key, after the
accelerator link counters in
`model_only_counters`, present in every run:

| Counter | Counted at |
| --- | --- |
| region_victims_changed | Each region-entry victim (dual, with two tables or the pool, or sectored) that is not the way `replacement` named, after the pool split's exception ([region victim choice](protocol.md#region-victim-choice)). Any allocation's victim counts, whatever its cause. With [warm-up](#warm-up) it counts measured records only. It is 0 under `replacement` and wherever the option is inactive |

With `fewest_lines`:

- **No counter changes its definition.** The option moves inclusion
  invalidations between region entries. Its effect shows in:
  - `region_victim_cached_lines` and its shares, and
    `directory_victims_empty.region`;
  - `invalidated_lines` and `dirty_writeback_lines` of the replacement causes
    (`directory_replacement`, and in the pool `split_replacement`), with their
    ProbeI, ProbeDone and ProbeData;
  - the misses with those causes.

  Directory evictions change only as the misses that allocate change. Misses
  can rise as well as fall, since a new region entry has one line and is the
  preferred victim.
- **The count is directory state.** Under `notify` the count equals the
  victim's cached lines as `region_victim_cached_lines` counts them, except
  with the non-inclusive filter: the histogram also counts the owner's hidden
  copies of the region's lines, and the rule does not (their bits are clear and
  they survive). Under `silent` stale bits count, so the two can order entries
  differently and `zero` can rise or fall.
- **Table searches:** none added. The bits are read from the set that the
  victim choice already reads.
- **Storage:** none. The count sums bits each entry already holds, so
  tracking_bits are unchanged.
- **Compare modes.** `compare_modes.py` runs `dual_fewest_lines`,
  `dual_pool_fewest_lines` and `region_sectored_fewest_lines`: `dual`,
  `dual_pool` and `region_sectored` with `fewest_lines`, at the same tables.
  summary.md puts each beside its base mode, with:
  - misses, and the `directory_replacement` and `split_replacement` miss causes;
  - region directory evictions, and the invalidated lines of the replacement
    causes;
  - the `region_victim_cached_lines` shares, and `region_victims_changed` per
    1,000 records;
  - messages and logical bytes.

  No column decides alone ([comparison discipline](#comparison-discipline)).

### Range policy counters

Status: **accepted** in [0021](decisions/0021-range-policy.md); implemented in
the model and scripts; model only (the RTL rejects `range_policy: trace`).
Results gain the `range_policy` field in `configuration`, after
`accel_coherence`, and one object, last in `model_only_counters`, present in
every run of every mode:

```text
"by_declared_policy": {
  "hardware": {read_ops, write_ops, cache_data_misses, cache_permission_misses,
               directory_demand_lookups, messages, logical_bytes, cached_lines_live_sum},
  "software": {the same eight keys},
  "uncached": {the same eight keys},
  "software_handoff_ops": N
}
```

- **Declared policy.** A line's declared policy is that of the trace's
  [`POLICY` declaration](trace-format.md#policy-declarations) containing it, or
  `hardware`, whatever `range_policy` and `mode` say. So the `trace`, `none` and
  software-mode runs of one trace split their counts the same way, by class of
  data. A trace with no declarations puts every count under `hardware`.
- **Attribution.** A READ or WRITE record's counts go to its target line's declared
  policy: its operation, its miss, its lookup, and every message of the record,
  its victim's release and any directory replacement it causes included. A
  HANDOFF's messages go, each, to the declared policy of the line the message
  carries (a flush's MemWrite and MemAck name one line). Under `range_policy:
  trace` that is always `software`, since only software-range lines are flushed.
  A READ or WRITE's messages follow the record, not the line each one names: the
  record caused its victim's release and any replacement, and a REGION probe under
  `none` can cover two declared policies, so only the record's target gives every
  message one policy. A HANDOFF has no target line, so its messages go by the line
  they carry. So `by_declared_policy.<policy>.messages` is not the count of
  messages about that policy's lines: with `range_policy: trace`, `hardware` can
  include a software-range victim's write-back (cause `software`), and `software` a
  hardware victim's PutM.
- **`cached_lines_live_sum`:** after each measured record, the lines of that
  declared policy of which some cache holds a valid copy, each once, summed.
- **`software_handoff_ops`:** HANDOFF records whose range holds a line declared
  `software`, whether or not they flush or invalidate anything.
- **Identities.** Each of the eight keys summed over the three policies equals its
  total (`messages` and `logical_bytes` the totals over `traffic_by_link`).
  [Warm-up](#warm-up) applies as to every counter.

With `range_policy: trace`:

- **Software ranges.** A software-range access is a hit or a data miss, never a
  permission miss, and makes no directory lookup. Its miss causes are `cold`,
  `cache_replacement` and `software`. Its messages have cause `software` and
  count on `directory_to_memory` and `memory_to_directory`, as software mode's
  do; its replaced line counts `invalidated_lines.cache_replacement` and, if
  dirty, `dirty_writeback_lines.cache_replacement`, and its HANDOFF maintenance
  `dirty_writeback_lines.software` and `invalidated_lines.software`. A clean
  software-range victim is not a `silent_evictions` count.
- **Uncached ranges.** An accelerator's access is a ReadNC or WriteNC, counted in
  `uncached_reads` and `uncached_writes` and as a lookup, never a hit or a miss, as
  under `accel_coherence: uncached`. A CPU's access counts as a hardware one.
- **Sums.** read_ops + write_ops = hits + misses + `uncached_reads` +
  `uncached_writes`. The miss causes sum to `directory_demand_lookups` less
  `uncached_reads` and `uncached_writes`, plus
  `by_declared_policy.software.cache_data_misses`.
- **Unchanged.** `empty_probe_targets` stays 0 under `notify`, since no probe
  reaches a software-range line. `tracking_bits`, the tables and
  `tracked_cache_lines` are the base mode's at each budget: software and uncached
  ranges free directory capacity, which shows as fewer evictions, probes and
  misses at equal bits. The policy map is page-table state, not directory
  storage, and is not counted, as cache tag and state bits are not.

**Compare modes.** `compare_modes.py` runs `line_ranges`, `region_ranges` and
`dual_ranges`: `line`, `region` and `dual` at each budget with `range_policy:
trace`, at the same tables. The experiment key `range_policies` (`software` or
`uncached`; default `none`) generates every trace of the experiment with that
`generate.py --range-policies` value, and a `_ranges` mode with `none` is an input
error. Every mode replays the same trace; the base modes, `software` and
`broadcast` run it under `none`. The `_ranges` modes run where `software` does
(generated workloads, not `random`), never on real traces, which declare nothing,
and are an input error with `region_sizes` or `cxl_traffic`. Results are model only
and synthetic. Summaries add, per 1,000 of each policy's own READ and WRITE
records, the median, min, max and ratio to line of `by_declared_policy.<policy>`'s
misses, lookups, messages and logical bytes (columns
`by_declared_policy.<policy>.<key>_per_1k_median` and the like, `<key>` one of
`cache_data_misses`, `cache_permission_misses`, `directory_demand_lookups`,
`messages` and `logical_bytes`), and per `_ranges` row
`tracked_line_share`: `hardware` plus `uncached` `cached_lines_live_sum` over
`cached_lines_live_sum`. summary.md sets each `_ranges` row beside its base mode at
the same budget and beside `software`, with misses, directory evictions, messages,
logical bytes, memory reads and writes, accelerator link crossings, and modeled
cycles with the software cost C. Software ranges get software mode's best-case
handoffs, so no row is read as hardware beating software, or the reverse; no
column decides alone ([comparison discipline](#comparison-discipline)).
`compare_modes.py` stops before any run when a `region_ranges` or `dual_ranges`
mode's region bytes do not divide a preset's `buffer_align`.

summary.md marks a `_ranges` cell from the run's own counters when only one of the
three `by_declared_policy` keys has any READ or WRITE: `software` alone, equal to
the software run; `uncached` alone, equal to the `<mode>_uncached` run; `hardware`
alone, equal to the base run. summary.csv gives that lone policy in
`ranges_single_policy` (blank for a mix and for every other mode). Marked cells
stay out of every cross-workload `_ranges` number (deciders.csv's means, worst and
best). A raw.csv saved before the counters reads every `by_declared_policy` column
blank, and its cells get none of the numbers made from them. Every `_ranges` table prints, beside the model-only and
synthetic labels: "Equal directory bits: the range map (page attributes, 2 bits
for each of the N declared pages) is not in `tracking_bits`. Roles are assigned per
buffer by the generators' rule, not measured. `live_entries_per_cached_line`
divides by every cached line, tracked or not; read it with `tracked_line_share`."

### Untracked accelerator counters

Status: **accepted** in [0017](decisions/0017-accelerator-coherence.md);
implemented in the model and in `compare_modes.py` (modes `line_uncached`,
`region_uncached`, `dual_uncached`, `software_uncached`, `line_self_invalidate`,
`region_self_invalidate` and `dual_self_invalidate`), and with
`tracked_accel_agents` ([0023](decisions/0023-mixed-accelerators.md); modes
`line_mixed`, `region_mixed`, `dual_mixed` and `software_mixed`); model only (the RTL
rejects these settings). They count the untracked accelerators only; a tracked
accelerator counts as a CPU does. Three keys follow
`hidden_filter` in `model_only_counters`, each present in every run and 0
with `accel_coherence: tracked`, except that `uncached_reads` and
`uncached_writes` also count the ReadNC and WriteNC of an uncached range under
`range_policy: trace` ([range policy counters](#range-policy-counters)):

| Counter | Counted at |
| --- | --- |
| uncached_reads | Each untracked accelerator READ served without its own cache: each ReadNC (every READ under `uncached`, every READ miss under `self_invalidate`), and in software mode with `uncached` each direct memory read |
| uncached_writes | Each untracked accelerator WRITE: each WriteNC, and in software mode with `uncached` each direct read-modify-write |
| self_invalidated_lines | Each valid untracked accelerator line invalidated by a HANDOFF to it under `self_invalidate` |

Effects on the other counters, with `uncached` or `self_invalidate`:

- **Operations.** An uncached access is no cache miss, so under `uncached`
  read_ops + write_ops = cache hits + cache misses + `uncached_reads` +
  `uncached_writes`, and under `self_invalidate` read_ops + write_ops = cache
  hits + cache misses + `uncached_writes`, since every ReadNC there is also a
  data miss. An untracked accelerator has no permission misses.
- **Lookups.** Each ReadNC and WriteNC counts one `directory_demand_lookups`
  and the demand [table searches](#table-searches) of a GetS or GetM in its
  mode. It is never bypass-eligible or an owner-region lookup.
- **Messages and bytes.** ReadNC and WriteNC count on `cache_to_directory`,
  DataNC and AckNC on `directory_to_cache`. ReadNC and AckNC have the common
  header and no payload, DataNC the common header and B, and WriteNC its own
  header and its size ([traffic](#traffic-data-movement-and-invalidation)). A
  ReadNC's transaction is ReadNC, its probes and their ProbeData, MemWrite,
  MemAck and ProbeDone, then MemRead, MemData and DataNC. A WriteNC's ends
  MemRead, MemData, MemWrite, MemAck and AckNC. `memory_line_reads` and
  `memory_line_writes` count those memory reads and writes. A WriteNC's
  MemWrite is no writeback: `dirty_writeback_lines` counts only the holders'
  ProbeData lines.
- **Probes.** A ReadNC's or WriteNC's probe is a demand probe for every
  counter: `invalidated_lines.coherence`, `downgraded_lines`,
  `false_invalidated_lines` and `collateral_downgraded_lines` (coarse region
  scope), `empty_probe_targets`, and the tracked agents' miss causes `coherence`,
  `false_invalidation` and `collateral_downgrade`.
- **Dual mode.** A ReadNC or WriteNC to a set presence bit probes the owner as
  a split would, but it is not a split: `split_line_allocations` and
  `split_owner_transfers` do not count it. Every ReadNC to a set bit sends
  ProbeS; when the owner's copy is already S it counts no downgrade, writeback
  or empty probe target. The owner's later write to that S copy is a permission
  miss with cause `coherence`, and its GetM or Upgrade counts
  `owner_region_lookups`, `bypass_eligible_lookups` and `merged_line_upgrades`,
  as after a [lazy merge](#dual-variant-counters), whatever `dual_merge` says.
- **Accelerator cache.** Under `self_invalidate` a replaced untracked accelerator line
  counts `invalidated_lines.cache_replacement` only (no message, and not
  `silent_evictions`, which counts `clean_eviction`'s drops), as a software
  cache's does. A self-invalidation counts `self_invalidated_lines` only, not
  `invalidated_lines`, whose `software` cause is software mode's.
- **Software mode with `uncached`.** A direct read counts
  `memory_line_reads`; a direct write counts `memory_line_reads` and
  `memory_line_writes`. Their messages have cause `software` and count on
  `directory_to_memory` and `memory_to_directory`. They are not misses.
- **Unchanged.** Every other counter keeps its definition, with untracked
  accelerators never registered.
- **Tracked and untracked accelerators together** (`tracked_accel_agents` K >
  0). A run has one untracked value, so the three keys are per value.
  `demand_by_role.accelerator` and `accelerator_link.accelerator` hold both
  kinds. The tracked accelerators' share follows from the keys. Under `uncached`
  an untracked access is no hit and no miss, so the tracked accelerators'
  `read_ops` and `write_ops` are `demand_by_role.accelerator`'s less
  `uncached_reads` and `uncached_writes`, every accelerator miss is theirs, and, in
  a hardware mode, their `directory_demand_lookups` are the role's less
  `uncached_reads` and `uncached_writes` (software mode has no lookups). Under
  `self_invalidate` (hardware modes only) their data misses are the role's less
  `uncached_reads` (each ReadNC is one untracked read miss), their `write_ops` are
  the role's less `uncached_writes` (each untracked WRITE is one WriteNC), every
  accelerator permission miss is theirs, and their lookups are as under
  `uncached`. Link crossings at an untracked accelerator are exactly the
  ReadNC, WriteNC, DataNC and AckNC messages of `traffic_by_opcode` in a hardware
  mode (it receives no probe and sends no release), and in software mode 2 ×
  `uncached_reads` + 4 × `uncached_writes` memory messages; the tracked
  accelerators' crossings are both roles' `accelerator_link` crossings less these.
  What cannot be separated under `self_invalidate`: the tracked accelerators'
  `read_ops` (an untracked read hit is a hit) and their share of the `cold` and
  `cache_replacement` miss causes, which an untracked read miss also takes.

**Budget.** At equal budget the directory gets the same tables, and so the
same `tracking_bits`, as the tracked run at that budget factor, with A
permission bits per entry, although it tracks only the CPUs' and the tracked
accelerators' caches. raw.csv and
summary.csv give `tracked_cache_lines`: the lines of the caches the directory
tracks, every agent's under `tracked` (the storage budget's cached lines) and
`cpu_agents` × `cpu_cache_lines` + `tracked_accel_agents` × `accel_cache_lines`
otherwise; 0 in software and broadcast mode. The untracked accelerators' mask
bits stay in every entry, never set.

**Compare modes.** `compare_modes.py` runs `line_uncached`, `region_uncached`,
`dual_uncached`, `line_self_invalidate`, `region_self_invalidate` and
`dual_self_invalidate`, each its base mode's
configuration at each budget with the value, and `software_uncached`,
software mode with `uncached`, run once per workload and seed like
`software`. With the experiment key `tracked_accel_agents` (K, required with
them and valid for the base config as the field is), it runs `line_mixed`,
`region_mixed` and `dual_mixed`, each its base mode's configuration at each
budget with `accel_coherence: uncached` and that K, and `software_mixed`,
software mode with the same two values, run once like `software`. They run only on workloads whose traces carry the handoffs
software mode needs (not `random`). summary.md sets each `_mixed` row beside its
base mode and its `_uncached` mode at the same budget, and `software_mixed`
beside `software` and `software_uncached`. Every `_mixed` table carries: "Model
only; synthetic workloads. K of X accelerators tracked, the first K by agent
number. Every generator gives all accelerators the same kind of job in equal or
nearly equal shares (any remainder goes to the lower-numbered, tracked ones): this
varies the policy across identical accelerators, not a GPU beside a DSA. Tables and
bits are the all-tracked run's, sized for every agent's cache; the directory tracks
`tracked_cache_lines`. One accelerator link factor for every accelerator."

**Comparison measure.** Total misses cannot rank these runs: an `uncached`
accelerator has no misses, and `self_invalidate`'s write-throughs are not misses.
They are read through messages, bytes, memory reads and writes, and modeled
cycles: the decider table of the [comparison summaries](#comparison-summaries)
and the [modeled latency](#latency-and-software-maintenance). With no timing,
every WRITE is its own write-through, so `self_invalidate`'s traffic is an
upper bound against a GPU L1 that coalesces writes.

### Broadcast mode counters

Status: **accepted** in [0018](decisions/0018-broadcast-mode.md); implemented
in the model and scripts; model only. [Broadcast mode](protocol.md#broadcast-mode) adds no
counter; results say `mode` `broadcast`. In it:

- `tracking_bits` is 0. `directory_demand_lookups`,
  `directory_release_lookups`, both table-search objects, the table evictions
  and peaks, the split counters, `bypass_eligible_lookups`,
  `owner_region_lookups`, and every `bypass`, `dual_variant` and
  `hidden_filter` key are 0, since nothing is searched. Requests are counted
  by opcode in `traffic_by_opcode`.
- Every demand sends A - 1 probes of cause `coherence`. `empty_probe_targets`
  counts each ProbeDone with held clear, so the unnecessary probe share is
  `empty_probe_targets` over the ProbeS and ProbeI messages of cause
  `coherence`, with no derivation. A ProbeS to a cache that holds the target
  in S changes nothing but answers held, so it is not counted as unnecessary,
  though line mode's S, Q row sends no probe there.
- The per-request share of unnecessary broadcasts, Cantin et al.'s measure
  (ISCA 2005), is `oracle_line_private_misses` over total misses
  ([oracle counters](#oracle-counters)): the requests no other cache could
  answer.
- A clean victim counts `silent_evictions` and
  `invalidated_lines.cache_replacement` and sends nothing. A dirty victim's
  PutM, MemWrite, MemAck and ReleaseAck have cause `cache_replacement`, as in
  line mode.
- Every message keeps the common header; the held bit uses the spare opcode
  value of the non-inclusive ProbeDone ([traffic](#traffic-data-movement-and-invalidation)),
  and a forwarded ProbeDone implies held, so the two values never combine.
- Miss causes: no directory or split replacement exists. With
  `read_grant: exclusive` an S fill is `sharer_present`, since an S grant
  means some cache answered held.
- The latency estimate charges no lookup: the ordering point's work is its
  messages.

### Oracle counters

Status: **accepted** (the plan's M14 spec); implemented; model only.
Two keys follow `self_invalidated_lines` in `model_only_counters`. Both
are present in every run, in every mode:

| Counter | Counted at |
| --- | --- |
| oracle_line_private_misses | Each cache miss, data or permission (a bypassed miss included), where no other agent's cache holds a valid copy of the target line when the record issues |
| oracle_region_private_misses | Each such miss where no other agent's cache holds a valid copy of any line of the target's region (R = `region_lines`, in every mode) |

- A valid copy is any valid line: S or M in a hardware cache, any valid line
  of a software cache, a software-range line under `range_policy: trace`, or a
  line of a self-invalidating accelerator's cache, stale or
  not. An `uncached` accelerator holds nothing, and its accesses are not
  misses.
- "When the record issues" is before the requester's own victim release and
  any probe of the record.
- A region-private miss is line-private, so
  `oracle_region_private_misses` ≤ `oracle_line_private_misses` ≤ total misses.
- They read cache contents, which vary with mode and budget, since a directory
  eviction removes copies. So a row set beside CGCT reads them at the
  conflict-free line reference ([comparison summaries](#comparison-summaries)).
- They count misses, not write-backs. CGCT's Fig. 2 counts write-backs too, so
  a row beside it says so.
- With [warm-up](#warm-up) they count the measured records, like every
  counter.

Example, R = 4, region G = lines G0-G3, region H = lines H0-H3, agents a and
b, and a holds only G0. b's miss on G1 is line-private (nobody else holds G1)
but not region-private (a holds G0). b's miss on H0 is both. a's write to G0,
which it holds in S, after b read G0, is neither: b holds G0.

### Occupancy, allocation and requester-role counters

Status: implemented in the model and scripts; model only. They give MGD's
average occupancy and entries per cached block (Figs. 2, 3 and 10), a region
density over all caches together, MGD's share of allocations that evict cached
blocks, CGCT's evicted-region histogram, and every miss and demand lookup
split by CPU and accelerator. Keys follow `oracle_region_private_misses`, before
the [accelerator link counters](#accelerator-link-counters), in this order.
Every key is present in every run of
every mode; with [warm-up](#warm-up) each counts measured records only.

| Key | Counted |
| --- | --- |
| line_entries_live_sum, region_entries_live_sum | After each measured record, the valid published entries of that type (the time series' `line_entries_live` and `region_entries_live`; in the pool, by type), summed over the measured records |
| cached_lines_live_sum | After each measured record, the lines of which some cache holds a valid copy, each line once however many caches hold it, summed |
| cached_regions_live_sum | After each measured record, the regions (R = `region_lines` lines, in every mode) with at least one such line, summed |
| line_entry_allocations, region_entry_allocations | Each entry of that type written into a slot: a line-mode or dual line entry (a split's, a [hidden-line allocation](protocol.md#non-inclusive-dual-rows)'s, or a CPU's "Neither" row's under [accelerator-owned regions](protocol.md#accelerator-owned-regions)), a region-mode entry (coarse or sectored), a dual region entry; in the pool, by type |
| directory_victims_empty | An object, `line` then `region`: each replaced entry of that type with no cached line (below) |
| region_victim_cached_lines | An object, `zero`, `one`, `two`, `three_or_more`: each replaced region entry (region mode, coarse or sectored, and dual region entries, in the pool too) by its number of cached lines |
| demand_by_role | An object, `cpu` then `accelerator`, each holding `read_ops`, `write_ops`, `cache_data_misses`, `cache_permission_misses`, `directory_demand_lookups`, and `data_miss_causes` and `permission_miss_causes` with the [miss causes](#miss-causes)' keys, for the records of agents of that requester role |

- **Valid copy.** As for the [oracle counters](#oracle-counters): any valid
  line in any cache, stale or not, a software cache's and a self-invalidating
  accelerator's included; an `uncached` accelerator holds nothing. The levels
  are cache contents, so they vary with mode and budget. They carry through
  the warm-up; only their sums restart.
- **A victim's cached lines** are the lines it tracks of which an agent it
  registers holds a valid copy when its replacement begins, before any probe:
  for a line entry, its line, held by an agent in its mask; for a coarse region
  entry, each of its R lines, held by an agent in its mask; for a sectored
  entry, each of its R lines, held by an agent in any line's mask; for a dual
  region entry, each line of its region that no line entry tracks, held by its
  owner. An untracked accelerator is never registered, so its copies never
  count. A victim with none is empty. A merged victim
  ([lazy merge](#dual-variant-counters)) or a hidden one
  ([non-inclusive filter](#non-inclusive-filter-counters)) counts its lines
  like any other, though its copies stay cached.
- **Notify and silent.** Under `notify` a release that leaves an entry with no
  registered agent frees it, which is no eviction, so a victim's agents still
  hold its lines and empty victims are 0, except with the owner bypass, whose
  conservative presence can keep an owner registered without a copy. CGCT's
  65.1% of evicted regions empty is a measure for `silent` runs, where a
  dropped clean copy leaves its entry.
- **Identities.** The four `region_victim_cached_lines` keys sum to
  `region_directory_evictions`, and `zero` equals
  `directory_victims_empty.region`; `directory_victims_empty.line` is at most
  `line_directory_evictions`. Without warm-up, each table's allocations are at
  least its evictions.
- **Requester role.** Agents 0 to `cpu_agents` - 1 are CPUs and the rest
  accelerators ([configuration](configuration.md#fields)). The requester role
  of a count is the role of the agent whose trace record started the work: its
  demand request, its release, its HANDOFF's maintenance, and any directory or
  split replacement, region victim probe or fill that request caused. In
  `demand_by_role` every count is of a record's own access, so its role is the
  record agent's: `read_ops` and `write_ops` are the measured READ and WRITE
  records, and the misses (a bypassed miss included), causes and demand
  lookups (each ReadNC and WriteNC included) count as the totals do. Each key
  summed over the two roles equals its total. With `cpu_agents` equal to
  `agent_count` the `accelerator` object is all 0.
- **Route.** These are sums over records, not time-series columns, so every
  run has them, warm-up applies as for every counter, and raw.csv carries them
  with no time-series file; the time series has them only with
  `timeseries_every` set, sampled once per window.

**Summaries** (`compare_modes.py`, model only). Measured records are
`read_ops` + `write_ops` + `handoff_ops`. Per run, each a ratio of that run with
`_median`, `_min` and `_max` over seeds in summary.csv, blank where its
denominator is 0 or blank:

- `line_table_average_occupancy`, `region_table_average_occupancy` and
  `pool_average_occupancy`: that type's live-entry sum (both types for the
  pool) over measured records times L, E or P; blank where the run has no such
  table.
- `live_entries_per_cached_line`: both live-entry sums over
  `cached_lines_live_sum`, MGD's entries relative to unique cached blocks.
  It is not `entries_per_cached_line`, the configured entries over the
  storage budget's cached lines.
- `region_entry_share`: `region_entries_live_sum` over both live-entry sums,
  in dual mode (two tables or the pool) only.
- `region_density`: `cached_lines_live_sum` over `cached_regions_live_sum`,
  the average cached lines per region holding one, over all caches together:
  a line two caches hold counts once, and a region counts if any cache holds
  one of its lines. HSC's region density and CGCT's lines per region are per
  cache, so the two differ where caches share regions, and this one is not
  split by role; set beside them, say so.
- `line_invalidation_rate` and `region_invalidation_rate`: that table's
  evictions less its `directory_victims_empty`, over its allocations: MGD's
  share of allocations that evict cached blocks. A merged or hidden victim
  keeps its copies, so with lazy merge or the non-inclusive filter the rate
  bounds the allocations that invalidated from above.
- `region_victim_cached_lines.zero_share`, `.one_share`, `.two_share` and
  `.three_or_more_share`: each key over `region_directory_evictions`.

Per 1,000 READ and WRITE records, with the usual `_per_1k_median`, `_min`,
`_max` and `_ratio_to_line`: `line_entry_allocations`,
`region_entry_allocations`, `directory_victims_empty.line` and
`directory_victims_empty.region`. Per 1,000 of the role's own READ and WRITE
records (its `read_ops` + `write_ops`; blank where it has none), the same four
columns for `demand_by_role.<role>.<key>`, with `<role>` `cpu` or
`accelerator` and `<key>` `cache_data_misses`, `cache_permission_misses`,
`cache_misses.total` (their sum), `directory_demand_lookups`, and each
`data_miss_causes.<cause>` and `permission_miss_causes.<cause>`. A saved
raw.csv without these counters reads them blank, and a group with such a run
gets none of these cells ([comparison summaries](#comparison-summaries)).

### Accelerator link counters

Status: implemented in the model and scripts; model only. In a CPU–accelerator
system the accelerator sits across a slower link (CXL, PCIe, NVLink-C2C), so a
message to or from it costs more than a local one. These counters split the
traffic by [requester role](#occupancy-allocation-and-requester-role-counters)
and count what crosses that link, for the
[accelerator link cost](#latency-and-software-maintenance). Two keys follow
`demand_by_role` in `model_only_counters`, before `region_victims_changed`.
Both are present in every run of
every mode; with [warm-up](#warm-up) they count measured records only.

| Key | Counted |
| --- | --- |
| accelerator_link | An object, `cpu` then `accelerator`, each holding the five `traffic_by_link` link classes in their order, each holding `messages`, `payload_bytes` and `logical_bytes` (as `traffic_by_link` counts them) of the messages that cross the accelerator link, a message counted once per crossing |
| accelerator_back_invalidations | An object, `cpu` then `accelerator`: each ProbeI of cause `directory_replacement` or `split_replacement` sent to an accelerator |

- **Endpoints.** A message on `cache_to_directory` or `directory_to_cache` has
  one endpoint: the agent whose cache sends or receives it, or an `uncached`
  accelerator itself. A FwdData (`cache_to_cache`) has two, the holder that
  sends it and the requester. A memory message (MemRead, MemData, MemWrite,
  MemAck) that the directory sends or receives in a transaction has none. A
  memory message that belongs to no directory transaction has the agent it
  serves: a software cache's fill and flush, a software-range line's fill,
  victim write-back and flush, an `uncached` accelerator's direct
  access in software mode, a miss served by the
  [owner bypass](protocol.md#bypass-path) or the
  [region buffer](protocol.md#buffer-bypass-path), and a
  [region fill](#region-fill-counters)'s reads.
- **Crossing.** A message crosses the link once for each endpoint that is an
  accelerator (0, 1 or 2). The directory and memory are on the CPUs' side
  (host-homed), as for the [CXL count](#modeled-cxlcache-traffic), so a FwdData
  between two accelerators crosses twice. Commit and CommitAck cross like any
  other cache-directory message, because the serial protocol sends them; the
  CXL count gives them 0.
- **Back-invalidation.** One per ProbeI message, a recall of tracking across
  the link: a coarse region victim or a `region_victim_probe: region` victim
  counts 1, a dual `per_line` victim one per present line, and a stale
  registration under `silent` counts though nothing is invalidated. A victim an
  accelerator only shares counts too: any replacement ProbeI to an accelerator
  is a recall handshake across the link.
- **Zero.** Every count is 0 with `cpu_agents` equal to `agent_count`.
  `accelerator_back_invalidations` never counts an untracked accelerator, which
  is never registered: with `accel_coherence` other than `tracked` it counts the
  ProbeIs to tracked accelerators (`tracked_accel_agents`) and is 0 when there are
  none. It is 0 in software and broadcast modes, which replace no directory entry.
  A message crosses once per accelerator endpoint, tracked or not: a ReadNC
  whose probe reaches a tracked accelerator crosses at both.
- **The CXL count.** On a run `--cxl-traffic` accepts (one CPU and one
  accelerator, line or dual mode), the CXL report's events equal the
  `accelerator_link` messages of both roles on `cache_to_directory` and
  `directory_to_cache`, less 2 × `demand_by_role.accelerator.directory_demand_lookups`
  (one Commit and one CommitAck per accelerator demand). Its
  `host_to_device_payload_bytes` and `device_to_host_payload_bytes` equal the
  `directory_to_cache` and `cache_to_directory` payload bytes of both roles.
  A test checks both. These identities are the host-homed count's, the
  default; the [device-homed](#modeled-cxlcache-traffic) count is the
  complement on the two cache-directory links.

**Summaries** (`compare_modes.py`, model only). Per 1,000 of the role's own READ
and WRITE records (its `read_ops` + `write_ops`; blank where it has none), with
the usual `_per_1k_median`, `_min`, `_max` and `_ratio_to_line`:
`accelerator_link.<role>.messages.total` and
`accelerator_link.<role>.payload_bytes.total`, the role's crossings and crossing
payload bytes summed over the five links, with `<role>` `cpu` or `accelerator`.
A saved raw.csv without these counters reads them blank, and a group with such a
run gets none of these cells ([comparison summaries](#comparison-summaries)).

### Region owner role counters

Status: **accepted** in [0024](decisions/0024-accelerator-regions.md), model
only. They show who owns dual region entries and whose demands split them, so
a run with [accelerator-owned regions](protocol.md#accelerator-owned-regions)
can be read against plain dual mode. Three keys follow
`accelerator_back_invalidations` in `model_only_counters`, before
`region_victims_changed`. All are present in every run of every mode, 0
outside dual mode; with [warm-up](#warm-up) they count measured records only.

| Key | Counted |
| --- | --- |
| region_entry_allocations_by_role | An object, `cpu` then `accelerator`: each dual region entry allocated (a "Neither" row), by its owner's role |
| splits_by_role | An object, `cpu` then `accelerator`, the requester's role, each holding `cpu_owner` then `accelerator_owner`, the region owner's role: each split, at Commit |
| split_owner_transfers_by_role | As `splits_by_role`, counting only the splits whose target's presence bit was set, so the line moved from the owner's region entry to a line entry (the `split_owner_transfers` splits) |

- **Identities.** In dual mode the two `region_entry_allocations_by_role`
  keys sum to `region_entry_allocations` (in a [mode switching](#mode-switch-counters) run, to
  its dual windows' share of it, since its region windows' entries have no dual owner), the four
  `splits_by_role` keys to
  `split_line_allocations`, and the four `split_owner_transfers_by_role` keys
  to `split_owner_transfers`. With `dual_region_owner: accelerator`,
  `region_entry_allocations_by_role.cpu` and every `cpu_owner` key are 0, and
  `line_entry_allocations` - `split_line_allocations` counts the CPU's
  "Neither" line entries (the non-inclusive filter, whose hidden-line
  allocations also make line entries, is rejected with it).
- **Reading them.** On a plain dual row, `region_entry_allocations_by_role.cpu`
  counts the region entries a CPU owned, which the accelerator-owned rule
  replaces by line entries, and `splits_by_role.accelerator.cpu_owner` the
  accelerators' splits of CPU regions, which become line transitions on the
  CPU's line entry (they save a probe only where that entry is S: under
  `read_grant: exclusive` a CPU's first read is M either way). Under the rule,
  `split_owner_transfers_by_role.cpu.accelerator_owner` counts the accelerator
  lines that moved to the line table because a CPU used them. On either row,
  `splits_by_role.accelerator.accelerator_owner` counts splits among
  accelerators, where private-region detection still acts under the rule.
  The probes a CPU's record sends across the accelerator link are in
  `accelerator_link.cpu`. In the pool, a region entry that a CPU's line
  allocation evicts has cause `directory_replacement` and is in neither pool
  counter; `accelerator_back_invalidations.cpu` and
  `demand_by_role.accelerator.data_miss_causes.directory_replacement` show it.
- **With lazy merge,** a line-entry victim whose only sharer is a CPU is
  checked and counts in `unmerged_single_sharer_victims` under the rule, but
  can never merge, since no CPU owns a region.
- **Compare modes.** `dual_role` is `dual` and `dual_pool_role` is `dual_pool`,
  each with `dual_region_owner: accelerator` at its base mode's tables and
  bits; with `region_sizes` they run once per R. A base config with no
  accelerator, or `cxl_traffic`, stops the experiment before any run.
  Before the results, summary.md prints one capacity table per base config,
  computed from the configs (`budget_capacities`), not from runs: budget, R,
  L and E (or P and slot bits), `cpu_agents` × `cpu_cache_lines`, and "short"
  where L (two tables) or P (the pool) is below that line count. It then sets
  each role mode beside its base mode at the same budget and R, with the
  experiment's `read_grant` (from the runs), total and coherence-caused
  misses, line and region directory evictions, messages, accelerator link
  crossings by role, memory reads and writes, modeled cycles, and, per 1,000
  READ and WRITE records, the ten keys above, `line_entry_allocations` -
  `split_line_allocations`,
  `demand_by_role.cpu.data_miss_causes.directory_replacement` and
  `.split_replacement` (CPU misses on replaced entries, the direct sign of a
  short table), and `accelerator_back_invalidations` by role. No column
  decides alone. Every such table carries: "Model only; synthetic workloads.
  `dual_role` and `dual_pool_role` are `dual` and `dual_pool` with region
  entries owned by accelerators only, at the same tables and bits. Every CPU
  line takes a line entry, so a role row whose line table (or pool) has fewer
  entries than the CPUs' caches have lines cannot track the CPUs' caches when
  they are full; the capacity table lists those rows, and their directory
  evictions may come from that shortfall as well as from the rule. A line both
  roles use is still split into a line entry, as in `dual`. With one
  accelerator the role decides every region entry; with several, a region two
  accelerators use is still split."
- A saved raw.csv without these counters reads them blank, and its
  `dual_region_owner` as `any`.

### Mode switch counters

Status: **accepted** in [0025](decisions/0025-mode-switching.md); implemented in
the model and scripts; model only. They count the cost of
[mode switching](protocol.md#mode-switching): each change of mode recalls every
directory entry. The `mode_switch` object follows `pool_walk` in
`model_only_counters`. It is present in every run of every mode, and every key is
0 when `mode_switch_window` is 0.

| Key | Counted |
| --- | --- |
| switches | Each recall: a window whose `mode_schedule` letter differs from the previous window's |
| recalled_entries | An object, `line` then `region`: each valid entry a recall removed, by type (line-mode and dual line entries; coarse region and dual region entries) |
| invalidated_lines | Each valid cached line a recall invalidated; a subset of `invalidated_lines.directory_replacement` |
| dirty_writeback_lines | Each dirty line a recall wrote to memory (one memory line write each); a subset of `dirty_writeback_lines.directory_replacement` |
| empty_probe_targets | Each recall ProbeI whose target held nothing in its scope (a stale registration under `silent`; 0 under `notify`); a subset of `empty_probe_targets` |
| traffic_by_link | The five link classes in `traffic_by_link`'s order, each `messages`, `payload_bytes` and `logical_bytes` of the recalls' messages; a subset of the `directory_replacement` traffic |

- **Where it counts.** A recall runs before the first record of its window and is
  counted with that record: in the [warm-up](#warm-up) (a recall in the warm-up
  window is not counted, and its copies' latest change, `mode_switch`, carries over), in the
  [time series](#time-series-and-event-log) window that record opens, and under
  the [requester role](#occupancy-allocation-and-requester-role-counters) of that
  record's agent. A recall ProbeI to a tracked accelerator counts in
  `accelerator_back_invalidations`; the recall's MemWrite and MemAck are the
  directory's and have no agent endpoint on the
  [accelerator link](#accelerator-link-counters), as a replacement's have none. The
  window's first record issues after its recall, so the
  [oracle counters](#oracle-counters) read the caches the recall left.
- **Not an eviction.** A recall frees entries without allocating one, so
  `line_directory_evictions`, `region_directory_evictions`,
  `directory_victims_empty` and `region_victim_cached_lines` do not count it. The
  peaks are over the whole run, whichever mode held the entries.
- **Mode-dependent counters.** A counter whose rule depends on the mode
  (`bypass_eligible_lookups`, `owner_region_lookups`, the table searches, the split
  and eviction counters) follows the mode of the record's window, and a run's value
  is the sum over its windows. A recall makes no table search: it reads each slot in
  turn, as choosing a victim does.
- **Identities.** Without warm-up, `data_miss_causes.mode_switch` ≤
  `invalidated_lines`, since each such miss follows one recall invalidation. A run
  whose schedule never changes letter counts 0 in every key and equals the fixed run
  of its mode. A switched run's `mode` (in `result.json` and raw.csv) is its first
  window's; `mode_schedule` gives the rest.
- **Storage.** A switched run configures every mode: line windows at
  `directory_line_entries`, region windows at `directory_region_entries`, dual
  windows at `switch_dual_line_entries` and `switch_dual_region_entries`. Its
  tracking_bits are the largest of the three modes' [formulas](#configured-metadata-storage)
  at those tables, since the recall leaves no two modes' entries live at once and
  one array of that many bits can hold each layout in turn. That reformatting is an
  assumption and is not counted, nor are the 2-bit mode register and the window
  counter, like replacement state.
- **Compare modes.** `switch_oracle` and `switch_profiled` need `line`, `region` and
  `dual` in the experiment, its key `mode_switch_window` N and `timeseries_every`
  N; the tables are line's L, region's E and dual's two tables at the budget and R,
  the config's `mode` is the schedule's first letter, and each runs once per R.
  `warmup_records` above 0 with a switch mode is an input error (the bound sums
  time-series windows, which cover every record). After the fixed runs, per workload, seed, grant, budget
  and R, the **oracle schedule** has letter i for the base mode with the lowest
  window i total misses in its time series; a tie keeps the previous window's mode
  if it is tied, and otherwise takes the first of line, region and dual.
  `switch_oracle` runs the trace under its own oracle schedule; `switch_profiled`
  under its profile source's: for a synthetic workload with two or more seeds, the
  next seed in the experiment's list, cyclically, at the same grant, budget and R,
  and for a real trace the trace the experiment's `profile_from` maps it to (none:
  no run). A source whose records with their values left out equal the run's (a
  seed-invariant workload) would give the run its own oracle schedule, so there is
  no `switch_profiled` run and summary.md names the workload. The hybrid oracle over the
  three base modes is the sum of those window minima. Both switch modes are in no
  cell, like software and broadcast: no row in `deciders_by_cell.csv` or
  `deciders.csv`, no smallest sufficient budget, no conflict-free ratio, and never a
  cell's best other mode. They are rows of raw.csv and summary.csv and of summary.md's
  Mode switching section, which prints the labels with every table that shows them.
  `plot_results.py` leaves both out of every figure. raw.csv carries every key above
  and `data_miss_causes.mode_switch` (a saved raw.csv without them reads 0, since the
  option did not exist), and on the two switch rows `mode_schedule` (the word),
  `profile_source` (workload and seed, or the trace; blank for `switch_oracle`),
  `oracle_bound_misses` (the sum of window minima for the row's workload, seed,
  grant, budget and R), `switch_dual_line_entries` and `switch_dual_region_entries`.
  For a switch row L is the line windows' table and E the region windows';
  `directory_entries`, `entries_per_cached_line` and the occupancy columns are blank
  (its L and E change between windows). `cacti_estimate.py` rejects a result with
  `mode_switch_window` above 0, naming the field.
- **Mode switching section.** summary.md gives, per workload, grant, budget and R:
  the best single base mode and its median total misses per 1,000 records, the
  oracle bound, `switch_oracle` and `switch_profiled`, each as a ratio to the best
  single mode, with `switches`, `data_miss_causes.mode_switch`, the recalls'
  messages and `modeled_cycles_per_op` with `_without_recall` and its sweep range,
  and per `switch_profiled` row the share of windows whose letter equals the run's
  own oracle letter. Each ratio is formed per seed (the quantity over that seed's
  best single base mode's total), then its median, min and max over seeds. The
  section claims no order between the bound and a switched row: a switched window
  starts empty, a fixed run's window warm. It prints these labels: "Oracle bound: per window, the best of line, region and
  dual, switching free; it uses the whole trace." "`switch_oracle`: that bound's own
  schedule, run with each change paid by a full recall. It uses the future: it is not
  a policy, and not a bound on a paid switch, since a schedule that changes less
  often can do better." "`switch_profiled`: the oracle schedule of another seed's or
  trace's fixed runs; no lookahead into this run. A synthetic preset's phases start
  at the same records in every seed, so the profile knows the phase structure."
  "Switch cost is an assumption:
  every entry recalled, every cached copy invalidated; modeled cycles are additive,
  with the recall's probes serial." "Storage: each mode at its own equal-budget
  tables, one live at a time; tracking bits the largest of the three." Model only;
  synthetic workloads are labeled synthetic. There is no winner rule.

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
  `tree_plru` bits, nor a [skewed pool](#skewed-pool-counters)'s stamps.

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
on, a dual region slot adds g = 2 bypass-state bits (1 with the
[resync](protocol.md#resync-at-revocation); g = 0 when off), and the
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
Reports give both and lead with `dual_bypass_charged`, the equal-storage
comparison; `dual_bypass` follows, labeled as keeping its tables outside B.

### Probe filter storage

Status: **accepted** in [0012](decisions/0012-probe-filters.md) and implemented
in `scripts/compare_modes.py`. With the resync, g = 1. The
filters' bits are tracking bits, each term 0 when its filter is inactive:

```text
filter_bits = A * bypass_filter_bits + split_filter_bits
dual:       L * (1 + T'_L + 2 + A) + E * (1 + T'_R + p(A) + R + g) + filter_bits
dual, pool: P * (2 + max(T'_L + 2 + A, T'_R + p(A) + R + g)) + filter_bits
```

The recently-split filter's period count is control state and is not
counted, like replacement state.

`compare_modes.py` runs dual mode with the experiment's bypass tables, merge
and pool off, in these modes:

- `dual_bypass_resync`, `dual_bypass_bloom<m>`, `dual_bypass_split` and
  `dual_bypass_resync_split`: `dual_bypass` with the option. Each dual table
  gets B / 2, so tracking_bits exceed B by filter_bits.
- A `_charged` twin of each: `dual_bypass_charged` with the option. Each dual
  table gets (B - bypass_table_bits - filter_bits) / 2.

The experiment keys are:

- `bypass_filter_sizes`: powers of two, each adding `dual_bypass_bloom<m>`
  and its twin;
- `split_filter_bits` and `split_filter_period`: required by the split modes.

The planned sizes are in [0012](decisions/0012-probe-filters.md#compare-modes).
Reports lead with the charged twins, as they do with `dual_bypass_charged`.
summary.md's owner bypass table gives, per 1,000 READ and WRITE records,
demand lookups and messages and logical bytes (each summed over
`traffic_by_link`) beside the empty and stale probes, with the bypassed-line
filter's skips and the recently-split filter's filtered grants: the filters
trade lookups for probes, so neither count decides alone
([0012](decisions/0012-probe-filters.md#decision), row 10).
summary.csv also has `bypass_filter_clears` per 1,000 records.

### Dual variant storage

Status: **accepted** in [0009](decisions/0009-mgd-dual-variant.md) and
implemented in `scripts/compare_modes.py`. Lazy merge adds no bits. A [pool](protocol.md#shared-pool) slot
is a valid bit, a type bit, and the larger of the two entry bodies. Both tags
lose the pool's set-index bits: with S = P / W sets,
T'_L = T_L - floor(log2(S)) and T'_R = T_R - floor(log2(S)). With g the
bypass-state bits (0, 1 or 2):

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
`dual_pool_index: hash` changes none of this: the stored tag is the unit
number shifted right by log2(S) under either index
([pool index](protocol.md#pool-index)), so T'_L, T'_R and the slot are the
same. So do `skew` and `skew_relocate`: the stored tag is u >> log2(S) in every
way ([skewed pool](protocol.md#skewed-pool)), and the CACTI estimate treats
the skewed pool as the same array, without its per-way index logic.

At equal budget the pool gets the largest whole number of sets within the
whole budget B, with the base line table's ways; there is no half.
`compare_modes.py` runs `dual_merge` (two tables as `dual`, merge on),
`dual_pool` and `dual_pool_merge` beside plain `dual`, which stays off, and
`dual_pool_hash` and `dual_pool_merge_hash`: `dual_pool` and
`dual_pool_merge` with `dual_pool_index: hash` at the same P, and
`dual_pool_merge_skew` and `dual_pool_merge_skew_relocate`
([skewed pool counters](#skewed-pool-counters)); a skewed mode also needs a
`tree_plru` base configuration, or the experiment stops before any run, naming
the mode. A hashed or skewed mode
needs S = P / W to be a power of two: an experiment that lists one at a budget
where it is not stops before any run, naming the budget and mode. The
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

### Region buffer storage

Status: **accepted** in [0011](decisions/0011-region-buffer.md) and
implemented in `scripts/compare_modes.py`. The directory is unchanged, so
coarse region mode's tracking_bits are too. The agents' tables are reported as
`bypass_table_bits`, apart from tracking_bits, with a permission bit per entry
beside the owner bypass's valid bit and tag:

```text
bypass_table_bits, region buffer: A * N_b * (2 + T_R - floor(log2(N_b / W_b)))
```

On the example configuration a 16-entry, one-set table is 16 * 26 = 416 bits
per agent, 832 for two (the owner bypass's are 400 and 800).
`compare_modes.py` runs mode `region_buffer`: coarse region mode with the
experiment's table size and `region`'s region table, its tables kept outside
B. Mode `region_buffer_charged` gives its one region table the largest size
within B - `bypass_table_bits` (dual's charged variant splits the rest
between two tables); a budget that leaves no set stops the experiment by the
usual rule. Plain `region` stays off. Reports lead with
`region_buffer_charged`, the equal-storage comparison; `region_buffer`
follows, labeled as keeping its tables outside B.

### Non-inclusive filter storage

Status: **accepted** in [0013](decisions/0013-non-inclusive.md); implemented
in `scripts/compare_modes.py`. The filter costs F =
`hidden_filter_buckets` × `hidden_filter_counter_bits` bits, added to
tracking_bits in line and dual mode, the pool included:

```text
line:       L * (1 + T'_L + 2 + A) + F
dual:       L * (1 + T'_L + 2 + A) + E * (1 + T'_R + p(A) + R) + F
dual, pool: P * (2 + max(T'_L + 2 + A, T'_R + p(A) + R)) + F
```

The owner bypass is rejected with the filter in dual mode, so g is 0 and the
probe filters are inactive. On the example configuration with 64 counters of
4 bits, line mode's 496 bits become 752.

At equal budget the filter is charged: `compare_modes.py` mode `line_hidden`
gets the largest line table within B - F, and `dual_hidden` the largest line
and region tables within (B - F) / 2 each, by the selection rule above. An
experiment that lists either mode sets `hidden_filter_buckets` and
`hidden_filter_counter_bits`; a budget that leaves no set stops it by the
usual rule. Report the achieved bits and F beside every result: raw.csv and
summary.csv have a `hidden_filter_bits` column (F, 0 with the filter off or
inactive), and summary.md sets `line` and `dual` beside the hidden modes with
their tables, tracking bits and F.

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
any run, naming the budget and mode. Software and broadcast mode have no
directory, so no budget applies to them. The mode switch modes get line's,
region's and dual's tables in turn, one live at a time, at the largest of their bits
([mode switch counters](#mode-switch-counters)). The untracked-accelerator modes, the
`_mixed` modes included, get
their tracked base mode's tables ([untracked accelerator counters](#untracked-accelerator-counters)),
and so do the range-policy modes ([range policy counters](#range-policy-counters)).
`dual_role` and `dual_pool_role` get `dual`'s and `dual_pool`'s tables
([region owner role counters](#region-owner-role-counters)).

**Region-size sweep.** An experiment may set `region_sizes`, a list of powers of
two. The budget B stays line mode's at each factor, which does not depend on R (the
line entry has no region term), so it is the same at every R. Every mode with
regions (`region` and its buffer, fill and accelerator modes, `region_sectored` and its fewest-lines mode, `dual` and its bypass, fill, merge, pool,
hashed-pool, skewed-pool, region-probe, fewest-lines, accelerator, fixed-split, role and `dual_hidden` modes, and the mode switch modes) runs once per R, with the largest tables within B by the
selection rule above at that R; `line`, `line_hidden`, `line_uncached`,
`line_self_invalidate`, `line_mixed`, `software`, `software_uncached`, `software_mixed` and `broadcast` run once. A larger R shortens
the region tag by a bit per doubling, so coarse region entries grow in number, while
the dual region entry's R presence bits and the sectored entry's R * (A + 1) bits
make those entries, and pool slots, fall. An R that leaves some table no set stops
the experiment like a budget does. Traces do not depend on R, so each one is
generated once and replayed at every R; its trace statistics use the base config's
region size. The rule gives these headline sizes at x1 (753,664 bits; arithmetic,
not results):

| R | Region E | Sectored E | Dual L + E | Pool P |
| --- | --- | --- | --- | --- |
| 4 | 35,888 | 19,312 | 15,072 + 17,120 | 30,144 |
| 8 | 37,680 | 11,952 | 15,072 + 14,480 | 28,976 |
| 16 | 39,664 | 6,784 | 15,072 + 11,408 | 22,832 |
| 32 | 41,856 | 3,632 | 15,072 + 7,680 | 15,376 |
| 64 | 44,320 | 1,888 | 15,072 + 4,704 | 9,408 |

## Comparison summaries

`scripts/compare_modes.py` keeps every run's counters in raw.csv and
summarizes them per workload, mode, read grant and budget: the median, min and
max over seeds of each count per 1,000 READ and WRITE records, and each
median's ratio to line mode at the same grant and budget. A real trace's
address stream is fixed, so it runs once per configuration, under its
manifest's write-value seed, and its median, min and max are that one run's.
raw.csv and summary.csv mark each workload `synthetic` or not, and summary.md
labels each real trace as [comparison discipline](#comparison-discipline)
requires.

- Coherence-caused misses are the [miss causes](#miss-causes) another agent or
  the directory caused: data causes `coherence`, `false_invalidation`,
  `directory_replacement`, `split_replacement`, `software` and
  `self_invalidation` (a HANDOFF's maintenance, like `software`) and
  `mode_switch` (a mode switch's recall), and permission
  causes `coherence`, `collateral_downgrade`, `sharer_present` and
  `region_sharer`. Excluded are `cold`, the agent's own `cache_replacement`,
  and `shared_grant`, which follows from the requester's own read being
  granted S with no other agent registered (the `read_grant` choice), not from
  any other agent. They are the misses that sharing, a coarser granularity or
  software maintenance caused, which a better directory, a finer granularity
  or no software maintenance could avoid. They explain a mechanism; they do
  not decide which mode wins (the winner rule below).
- The smallest sufficient budget, per workload, directory mode and read grant,
  is the smallest budget from which every larger budget keeps the median
  coherence-caused misses within (1 + t) times those at the largest budget,
  with t the experiment's `sufficient_threshold` (default 0.05). A budget with
  fewer misses than the largest passes too. Requiring every larger budget to
  pass keeps a lucky small budget below a failing one from counting. With 0
  coherence-caused misses at the largest budget, only budgets with 0 pass. A
  mode with a budget missing (all its runs failed) or run with fewer seeds
  than the experiment's (one for a real trace or a seed-invariant workload in
  a rebuilt summary) has no answer; summary.csv's
  `smallest_sufficient_incomplete` names those budgets. The budget says where
  a mode's own misses stop falling, not how it compares with another mode, so
  summary.md shows each mode's misses at its largest budget next to line
  mode's. The method is adapted from Zebchuk et al., MICRO 2013 (MGD, sections
  5.2 and 5.3), with coherence-caused misses as the measure and the
  every-larger-budget condition added.
- **Winner rule: provisional (misses); rule deferred.** Not implemented; until
  the authors choose a rule, summaries report every decider with its
  conditions instead (the decider table below). A cell is one workload, read grant, budget and R (line
  mode's one run per grant and budget stands at every R). A mode wins the cell
  only if its median total misses (`cache_data_misses` +
  `cache_permission_misses`) per 1,000 READ and WRITE records are below 0.95
  times the lowest median of line, region and dual other than itself. So at
  most one of the three wins a cell, and any other mode wins only by beating
  all three by more than 5%. Where that lowest median is 0 nothing wins; a
  cell without a winner is reported as "no winner". Software mode has no
  budget or grant, so it is in no cell. summary.csv marks each winning row
  (`wins`, 1 or 0) and summary.md lists each cell's winners. Coherence-caused
  misses do not decide, because a large share of their differences between
  modes only relabels misses: a line-mode directory replacement back-invalidates
  a line that the agent's own cache would have replaced before its next use,
  so that miss changes its cause, not the count
  ([relabeling](../workload-wins.md#2-why-the-existing-results-are-not-enough-relabeling)).
  Demand lookups do not decide
  either: a miss served by the owner bypass or a region buffer makes no
  lookup, so lookups would count those misses as avoided.
- **Broadcast baseline.** The baseline is the broadcast-mode run
  ([protocol](protocol.md#broadcast-mode)): 0 tracking bits, and every demand
  probes all A - 1 other agents. Beside its rows (shown as the bullet on
  broadcast mode below says), summary.md gives per workload and read grant,
  as medians over seeds:
  - its probes (ProbeS and ProbeI of cause `coherence`) and
    `empty_probe_targets` per 1,000 records, and the unnecessary probe share,
    `empty_probe_targets` over those probes (summary.csv
    `unnecessary_probe_share`, median, min and max over seeds of each run's
    share; blank in every other mode);
  - the per-request share, `oracle_line_private_misses` over total misses:
    Cantin et al. (ISCA 2005) count unnecessary broadcasts per request, which
    this gives, while the probe share counts messages.

  A ProbeS to a cache that holds the target in S answers held, so the probe
  share counts it as needed, although a line directory sends no probe there.
  Broadcast sends PutM for a dirty victim and nothing for a clean one, so
  release traffic differs from line mode's under `notify`. Under `notify`, and
  under `silent` with `read_grant: shared`, broadcast's misses, caches and
  memory equal line mode's at a budget that evicts no directory entry; that is
  a test ([broadcast mode](protocol.md#broadcast-mode)), not a summary rule.
- **Hybrid oracle.** A bound on what switching modes could gain, with
  switching free. Per workload it takes each workload's best mode. Per phase,
  from time series with the same `timeseries_every` of one trace and seed in
  several modes, its misses are the sum over windows of the lowest window
  total misses among those modes, compared with the best single mode's total
  over the same windows. Label it "oracle bound" with its window size: it
  uses the whole trace, and a real switch pays for each change. With the
  [mode switch modes](#mode-switch-counters), `compare_modes.py` computes it
  over line, region and dual and runs its schedule with each change paid for
  (`switch_oracle`).
- Bypass-eligible lookups and their share of demand lookups are reported as
  an upper bound, with the limits [above](#bypass-eligible-lookups).
  Owner-region lookups and their share sit next to them, as the owner-bypass
  input [above](#owner-region-lookups).
- Software mode (and `software_uncached` and `software_mixed`) runs once per workload and seed, since neither a budget nor
  the read grant applies. Its group has a blank budget and grant and no ratio
  to line mode in summary.csv; summary.md shows it once per workload with its
  ratios to line mode at each grant and budget. Software caches have no
  permission states, so they have no permission misses, and the data-miss
  ratio compares data misses only. Workloads whose traces lack the handoffs
  software mode needs (`random`) get no software run.
- Broadcast mode runs once per workload, read grant and seed, since no budget
  applies but the read grant does. Its group has a blank budget and no ratio
  to line mode in summary.csv; summary.md shows it once per workload and read
  grant with its ratios to line mode at each budget of that grant.
- With `region_sizes`, raw.csv, summary.csv and summary.md carry `region_lines`,
  blank for the modes that run once (see [storage budgets](#storage-budgets)). Each mode's summary and smallest sufficient
  budget are per R; ratios to line mode use line mode's one run per grant and
  budget.
- summary.csv gives a percentile bootstrap 95% interval of the median over seeds
  (`_ci95_low`, `_ci95_high`) for coherence-caused misses and total misses (all
  data and permission misses) per 1,000 records: 10,000 resamples of the seeds'
  values with replacement from a fixed RNG seed, the 2.5th and 97.5th
  percentiles of their medians. There is no interval where every seed gives the
  same value, so none for a real trace's one run or a seed-invariant workload.
  summary.md shows it in brackets after the median, and the misses-versus-budget
  figures draw it in place of the min-max band.
- A summary can be rebuilt from saved raw.csv files without rerunning
  (`compare_modes.py --summarize-from`). An experiment split across result
  directories is summarized as one; a synthetic workload whose rows cover a
  single seed of a several-seed experiment is taken as seed-invariant (its
  addresses do not follow the seed), so that seed stands for all of them: no
  interval, and its smallest sufficient budget needs one run per budget.
  summary.md names those workloads.
- Saved raw.csv files with and without the columns this specification adds
  summarize together. A missing column that the old run could only have
  counted as 0, because its option did not exist (`uncached_reads`,
  `uncached_writes`, `self_invalidated_lines`,
  `data_miss_causes.self_invalidation`, the ReadNC, WriteNC, DataNC and AckNC
  traffic, `tracked_cache_lines` as the cached lines), reads as that value.
  A missing column that measures something the old run had
  (`oracle_line_private_misses`, `oracle_region_private_misses`, the
  [occupancy, allocation and requester-role counters](#occupancy-allocation-and-requester-role-counters)
  and the [accelerator link counters](#accelerator-link-counters))
  reads blank, and so does every summary cell computed from it.
- Workloads whose pattern is `adversarial` are built to defeat a mode, so they
  are in no geometric mean or other number taken across workloads; summary.md
  lists them in their own section, and the storage figure shows them only in
  their own panels.
- The storage figure (`plot_results.py`, `storage-vs-misses`): x is the bits
  used, tracking_bits plus all agents' bypass tables, which is about the budget
  for the equal-storage modes (within one set, the charged modes' tables
  included) and the budget plus the tables for `dual_bypass` and
  `region_buffer`. y is the geometric
  mean over the non-adversarial workloads of the median coherence-caused misses
  per 1,000 records over line mode's at budget factor 1, with both floored at
  0.1 per 1,000 records, so a workload whose line mode at x1 has none (handoff)
  stays defined, at ratio 1 where the mode has none either. One point per mode,
  budget and R, plus a panel per workload; software, which has no bits, is a
  horizontal line where it ran on every workload of the panel.

The rules below line our results up with prior work's numbers. They are
computed from saved raw.csv files (and each run's `result.json`, which
raw.csv's `result_path` names, for the CACTI area) with no reruns. Every
column name is exact.

- **Base modes.** `line`, `region` and `dual`. Every other directory mode is a
  variant of one of them. Software and broadcast mode have no budget, so they
  are in no cell and are never a cell's best other mode; they are rows of
  their own.
- **Derived counts.** `directory_lookups.total` is `directory_demand_lookups`
  + `directory_release_lookups`, the lookups the latency estimate charges.
  `cache_misses.non_cold` is `cache_misses.total` -
  `data_miss_causes.cold`. Both are per-1,000 metrics like the others, with
  `_median`, `_min`, `_max` and `_ratio_to_line` columns.
- **Conflict-free reference** (MGD's Sparse-infinity denominator). Per
  workload and read grant, `conflict_free_budget` is the smallest budget at
  which line mode's `line_directory_evictions` is 0 in every seed and stays 0
  at every larger budget (counted over the measured records, as every counter
  is). Every summary row of that workload and grant gets
  `cache_misses.total_per_1k_ratio_to_conflict_free_line` and
  `cache_misses.non_cold_per_1k_ratio_to_conflict_free_line`: its median over
  line mode's at that budget (line's one run stands at every R). Software
  rows have no grant, so summary.md gives their ratio at each grant. Where no
  budget qualifies both columns are blank, and summary.md says the experiment
  needs a larger budget.
- **Storage in the papers' units.** Each row gets `directory_entries` (L, E,
  L + E or P; 0 for software and broadcast), `entries_per_cached_line`
  (directory_entries over the cached lines of the storage budget, from the
  experiment's base configuration), `tracking_kib` (tracking_bits / 8,192:
  KiB of 1,024 bytes, the papers' KB) and `tracking_percent_of_cache_data`
  (100 × tracking_bits over the cache data bits of
  [configured storage](#configured-metadata-storage)). Budgets set equal
  bits; an equal-entries point is a hand-chosen budget or configuration and
  states its bits. CACTI area relative to line mode at x1 is
  [the CACTI estimate](#area-and-energy-estimate)'s `area_ratio_to_line_x1`.
- **Decider table.** For each cell (workload, read grant, budget and R, line's
  one run standing at every R), each mode in it, and each decider:
  `cache_misses.total`, `cache_misses.non_cold`, `logical_bytes.total`,
  `messages.total`, `directory_lookups.total`, `modeled_cycles_per_op`
  (below) and `modeled_cycles_per_op_link_k4`, modeled cycles per operation at
  the [accelerator link cost](#latency-and-software-maintenance)'s k = 4 and
  s = 0, labeled "modeled; model-only; link factor k = 4, a cross-platform
  ratio, assumption", and "synthetic" where the workload is; it has no sweep
  columns. The ratio is the mode's median per 1,000 READ and WRITE records
  (per operation for modeled cycles) over the best other base mode's: the
  lowest median of that decider among `line`, `region` and `dual` in the cell,
  leaving out the mode itself. Software and broadcast get the ratio to the
  best base mode of each cell of their workload: every grant and budget for
  software, their own grant for broadcast. A ratio is blank where the best
  other median is 0, and 1 where the mode's median is 0 too.
  `deciders_by_cell.csv` has one row per cell, mode and decider, with columns
  `workload`, `synthetic`, `mode`, `read_grant`, `budget`, `region_lines`,
  `decider`, `median`, `best_other_mode`, `best_other_median` and `ratio`,
  and for `modeled_cycles_per_op` also `ratio_sweep_min` and
  `ratio_sweep_max`: the least and greatest ratio, against the same best other
  mode, over the coefficient settings of the
  [latency sweep](#latency-and-software-maintenance).
- **Decider aggregates.** `deciders.csv` has one row per mode, read grant,
  budget, R, decider and workload class (`synthetic` true or false, kept
  apart; adversarial workloads left out), with columns `workloads` (those
  with a ratio), `geometric_mean_ratio` (blank if any ratio is 0),
  `arithmetic_mean_ratio`, `harmonic_mean_ratio` (blank if any ratio is 0),
  `worst_ratio` and `worst_workload` (the largest ratio), `best_ratio` and
  `best_workload`, and `wins_below_1` and `wins_below_0_95` (workloads whose
  ratio is below 1, and below 0.95). summary.md leads with the geometric mean
  beside the worst workload; a row set beside a paper uses that paper's own
  mean (HSC and CGCT arithmetic, MGD harmonic). These are counts per decider,
  each with its conditions stated (equal budget bits, cold misses in or out,
  and for modeled cycles the coefficient sweep), not a winner rule.
- **Lookups removed** (HSC Fig. 9). Each row with a directory gets the share of
  line mode's and of coarse region mode's lookups it removes, in the same
  cell, from the medians: `lookups_removed_vs_line_demand` = 1 - its
  `directory_demand_lookups` over line mode's, and
  `lookups_removed_vs_line_demand_release` the same with
  `directory_lookups.total`; `lookups_removed_vs_region_demand` and
  `lookups_removed_vs_region_demand_release` against `region`, blank when the
  experiment has no `region` run. Line mode is HSC's denominator (its block
  directory); region mode stands beside it. summary.md shows them for the
  region buffer and owner bypass modes.
- **Paired intervals.** Runs of one workload and seed replay the same trace,
  so ratios can be paired by seed. For each row and seed s, the per-seed ratio
  is the row's count in seed s over the reference's in seed s, for
  `cache_misses.total` and `cache_misses.non_cold`, against line mode at the
  same grant and budget and against the conflict-free reference. summary.csv
  gives `cache_misses.total_per_1k_ratio_to_line_ci95_low`,
  `cache_misses.total_per_1k_ratio_to_line_ci95_high`,
  `cache_misses.total_per_1k_ratio_to_conflict_free_line_ci95_low` and
  `cache_misses.total_per_1k_ratio_to_conflict_free_line_ci95_high`, and the
  same four with `cache_misses.non_cold` in place of `cache_misses.total`: a
  percentile bootstrap of the median per-seed ratio, 10,000 resamples of the
  seeds with replacement from RNG seed 548, the 2.5th and 97.5th percentiles,
  as for the median intervals above. It is an interval for the median
  per-seed ratio, set beside the ratio of medians. There is none with fewer
  than two seeds, where every seed gives the same ratio, or where any seed's
  reference count is 0.
- **Modeled cycles and directory busyness** (labeled modeled; their
  definitions are in [latency](#latency-and-software-maintenance)).
  summary.csv gives `modeled_cycles_per_op_median`,
  `modeled_cycles_per_op_min`, `modeled_cycles_per_op_max`,
  `modeled_cycles_per_op_ci95_low` and `modeled_cycles_per_op_ci95_high` over
  seeds, `modeled_cycles_per_op_sweep_min` and
  `modeled_cycles_per_op_sweep_max` (medians over seeds of each run's sweep
  minimum and maximum), `modeled_cycles_per_op_ratio_to_line`, and
  `directory_busy_share_median`, `directory_busy_share_sweep_min` and
  `directory_busy_share_sweep_max` (medians over seeds of each run's base value, sweep
  minimum and sweep maximum). summary.md names the coefficient file.
  `modeled_cycles_per_op_link_k4_median`, `_min` and `_max` are the same over
  seeds at the link factor k = 4, blank for a group with a run saved before the
  [accelerator link counters](#accelerator-link-counters).
- **Oracle shares.** `oracle_line_private_share` and
  `oracle_region_private_share` are the [oracle counters](#oracle-counters)
  over `cache_misses.total`, in `oracle_line_private_share_median`,
  `oracle_line_private_share_min`, `oracle_line_private_share_max`,
  `oracle_region_private_share_median`, `oracle_region_private_share_min` and
  `oracle_region_private_share_max`; the counters are per-1,000 metrics too. A row set beside CGCT's Fig. 2 reads them at the
  conflict-free budget in line mode, and says they count misses, not
  write-backs.
- **Occupancy, allocations and roles.** The average occupancy, region
  density, invalidation rates, evicted-region histogram and per-role columns
  are defined with [their counters](#occupancy-allocation-and-requester-role-counters).
- **Accelerator link.** The per-role link columns are defined with
  [their counters](#accelerator-link-counters).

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
- Report area, read and write energy per access, and leakage. Dynamic energy
  per table = searches * read energy + updates * write energy. Searches are the
  table's [table searches](#table-searches), the three classes summed. Updates
  are not counted: they are an assumed number per search
  (`--updates-per-search`, default 1), stated with every result.
- The shared pool is one array: its searches are those of both counters, each
  one pool read.
- Leakage energy per table = its leakage power * the modeled trace time: the
  run's total modeled cycles at the base coefficients of the
  [latency estimate](#latency-and-software-maintenance), over an assumed clock
  (`--clock-ghz`, default 1). It depends on those coefficients, so report it
  apart from dynamic energy.
- Directory energy is dynamic plus leakage energy over the active tables,
  given in total and per 1,000 READ and WRITE records. Agent-side tables (the
  owner bypass tables, a region buffer, a probe filter) are outside it; say so
  with every result.
- Label the numbers "CACTI estimate", never synthesized area, and report
  tracking_bits beside them.
- `area_ratio_to_line_x1` is a result's total area over CACTI's area for line
  mode's table at budget factor 1 of the same configuration: L is the cached
  lines of the [storage budget](#storage-budgets), rounded down to whole sets
  of `directory_line_ways`, or any whole number when the configuration's line
  table is fully associative (ways equal to entries). Software and broadcast
  results have no table, so their ratio is 0.

### Sky130 synthesis estimate

Synthesized directory tables ([0003](decisions/0003-line-rtl-interface.md),
section 11) store each set as one word of fakeram macros, whose area, timing,
leakage and energy come from CACTI. Label every such number "Sky130 synthesis;
SRAM from CACTI (fakeram)", never Sky130 SRAM.

- Report `macro bits` (sets × banks × bank width: tracking_bits plus
  replacement state plus bank padding) beside tracking_bits and the
  equal-bits target.
- Synthesized tables have power-of-two set counts. A table's area and leakage
  at equal bits are labeled linear interpolations in tracking bits between its
  two bracketing points, shown with both; read and write energy per access and
  the read path are given per point, never interpolated.
- Report macro area and logic area apart, leakage apart from dynamic energy,
  and per-access read and write energy from CACTI's `cacti.cfg.out`, summed
  over a set's banks; the flow's macro dynamic power is not per-access energy.
  Label paths "macro timing from CACTI at one corner; path differences between
  modes mostly reflect bank width and depth".
- A whole-directory design with SRAM tables reports its tracking bits over the
  equal-bits target and its macro bits; its total area is never compared across
  modes as equal storage (the table-alone points are that comparison).
- Directory energy from these points: dynamic energy per 1,000 READ and WRITE
  records = searches × read energy + updates × write energy per table, searches and
  assumed updates as in the CACTI estimate above; leakage as power (µW, macro +
  logic), never multiplied by a modeled time. A mode whose equal-bits shape was not
  synthesized gets its two bracketing points' energy, never an interpolated energy.
  Every mode in one table uses these points; the 22 nm CACTI estimate is not mixed in.
- RTL cycles from the SRAM build say so ("SRAM tables, behavioral memory")
  beside the flip-flop build's, which stays the build of record.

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

A miss that skips the directory (a data miss served by the
[owner bypass](protocol.md#bypass-path) or the
[region buffer](protocol.md#buffer-bypass-path)) makes no directory lookup and
sends no cache-to-directory or directory-to-cache message, Commit included.
Its MemRead and MemData count on `directory_to_memory` and
`memory_to_directory` ([owner bypass counters](#owner-bypass-counters)), so
the estimate charges those links' coefficients, standing for the cache's own
crossings to and from memory, plus the payload and `memory_read_cycles`. No
coefficient is added. The report gives `bypassed_misses` beside the totals
and the price of one such miss:
`directory_to_memory_message_cycles + memory_read_cycles +
memory_to_directory_message_cycles + B * payload_cycles_per_byte`. An option
whose misses skip the directory counts their memory messages the same way.
`directory_lookup_cycles` is charged per demand or release lookup, whatever
its table searches: the estimate assumes both dual tables are searched at once
and that internal searches add no time.

An untracked accelerator's ReadNC, WriteNC, DataNC and AckNC, and the memory
reads and writes of their transactions, are charged by the same link, payload
and memory coefficients, and each ReadNC and WriteNC by
`directory_lookup_cycles`, as the demand lookup it is. A self-invalidation has
no coefficient and costs nothing; the report gives `self_invalidated_lines`
beside the totals. Broadcast mode makes no lookup, so its ordering point's
work is charged only through its messages.

**From raw.csv.** raw.csv holds every counter the estimate reads, so
`latency_estimate.py`'s cost model also runs on each raw.csv row, with no
rerun. Per row it gives `modeled_cycles` and `modeled_cycles_per_op` (over
READ and WRITE records) at the base coefficients, and
`modeled_cycles_per_op_sweep_min` and `modeled_cycles_per_op_sweep_max`, the least and greatest
per-operation value over the one-at-a-time sweep, the base setting included.
The software cost C applies to rows whose configuration mode is software
(`software`, `software_uncached`, `software_mixed`), and to rows with `range_policy: trace`
(the `_ranges` modes) over their software ranges, with
`by_declared_policy.software_handoff_ops` in place of `handoff_ops` (below).

**Directory busyness.** Per row, `directory_busy_share` is
`directory_lookup_cycles` × `directory_lookups.total` over `modeled_cycles`,
at the base coefficients, with `directory_busy_share_sweep_min` and
`directory_busy_share_sweep_max` over the same sweep. It is the share of the modeled, serial trace
time spent in directory lookups, and is labeled modeled. It is not
contention: this machine runs one operation at a time, so nothing queues at
the directory, and measuring contention needs concurrency, which is out of
scope. Software and broadcast rows are 0.

**Accelerator link cost.** The coefficient file's top-level `accelerator_link`
mapping, beside `coefficients` and outside it, gives the link factor k
(`link_factor`: value 1, points 3, 4, 5 and 6) and the eviction surcharge s
(`eviction_surcharge`: value 0, points 0, 1 and 2), each with a note. The sweep
above does not read it, so every column above is at k = 1 and s = 0. Summed over
both roles of the [accelerator link counters](#accelerator-link-counters), at
the base coefficients:

    modeled(k, s) = modeled
      + (k - 1) × Σ_link crossings[link] × <link>_message_cycles
      + (k - 1) × payload_cycles_per_byte × crossing payload bytes
      + s × k × directory_to_cache_message_cycles × back-invalidations

It is exact at k = 1 and s = 0. Each crossing adds k - 1 local messages, so a
FwdData that crosses twice costs 2k - 1. The surcharge charges each back-invalidation s more messages across
the link, for the recall handshake. Per raw.csv row, `latency_estimate.py
--raw-csv` adds `modeled_cycles_per_op_link_k3`, `modeled_cycles_per_op_link_k4`,
`modeled_cycles_per_op_link_k5` and `modeled_cycles_per_op_link_k6` (s = 0), and
`modeled_cycles_per_op_link_k4_s2` (k = 4, s = 2), per READ and WRITE record,
blank for a row saved before the counters. They are modeled and model-only; k is
a cross-platform ratio (CXL FPGA studies and the GH200 bandwidth ratio), an
assumption not measured here, and which mode it favors is an open result.

A region fill's messages and memory reads have cause `prefetch`. The additive
total charges them like any others, as if the fill delayed the demand; the
report also gives the total without them, as if the fill overlapped other
work entirely, as a real fill off the demand's critical path would. The fill's
memory reads are its `prefetch` MemRead messages, one line each, since
`memory_line_reads` has no cause. A filled line never used costs its read in
both totals.

A [mode switch](#mode-switch-counters)'s recall is priced like any other
messages and memory writes, all of them serial, as if no recall probe overlapped
another; a real recall could overlap them. Per raw.csv row with a switch,
`modeled_cycles_per_op_without_recall` is the base estimate less the recalls' own
cost: each link's `mode_switch.traffic_by_link` messages at that link's
coefficient, their payload bytes at `payload_cycles_per_byte`, and
`mode_switch.dirty_writeback_lines` at `memory_write_cycles`. The misses after a
switch stay in both. Walking the slots to find the entries is not charged, an
assumption. At the base coefficients a recalled clean line entry costs 20 cycles
(ProbeI and ProbeDone) and a dirty one 166 (also ProbeData and MemWrite with
their payload, the memory write and MemAck).

Software maintenance counters include handoff_ops, software_flush_lines (dirty
producer lines actually written, reported as `dirty_writeback_lines.software`),
invalidated_lines.software (consumer lines invalidated by a HANDOFF), and flush
payload bytes B * software_flush_lines (the payload of the flushes' `software`
MemWrite messages; the accelerator's direct writes under `accel_coherence:
uncached` add MemWrite payload that is no flush). Clean/absent producer lines
cause no flush.
Ordinary dirty replacement writes are separate from explicit flushes: they count
as `dirty_writeback_lines.cache_replacement`. Both software counters are 0 in
hardware modes, where HANDOFF does no maintenance except a self-invalidating
accelerator's ([untracked accelerator counters](#untracked-accelerator-counters)),
which counts only `self_invalidated_lines`, and except the software-range lines
of `range_policy: trace`, which count both. A `trace` row's C is
`by_declared_policy.software_handoff_ops` × c_handoff +
`dirty_writeback_lines.software` × c_flush + `invalidated_lines.software` ×
c_invalidate: a HANDOFF that covers no software-range line needs no
maintenance and costs nothing. Software mode's
`tracking_bits` is 0 and it counts no directory lookups.

Synchronization/instruction overhead is not implemented by this trace-driven
machine. If estimating software cost, publish units and all coefficients, e.g.
C = handoff_ops * c_handoff + software_flush_lines * c_flush
  + invalidated_lines.software * c_invalidate, with memory-transfer costs stated
as included or added separately. c_handoff covers the release/acquire
synchronization; a range scan is a separate per-line charge (below). No
coefficient is measured: the values in
`configs/experiments/latency-coefficients.yml` are labeled assumptions with a
sweep. Do not
present maintenance message counts or estimated C as measured instruction time.

`scripts/latency_estimate.py` reports C as its own component of a software-mode
or `range_policy: trace` estimate, and 0 in other hardware runs. The flushes' memory traffic is added
separately, by the message and memory-write components, so c_flush and
c_invalidate cover only the per-line maintenance work. Its three coefficients
are labeled assumptions in the coefficient file and are swept like the others.

**Break-even against software.** Software mode is a best-case baseline: a
programmer who places every handoff exactly. Every software number is model only and
states its handoff scope: exact (a HANDOFF covers just the lines its writer changed)
or structure (a whole buffer, so software also invalidates unchanged lines), from the
preset's `structure_handoffs` or its pattern's documented scope
([generators](../workloads/generators/README.md)). `scripts/software_baseline.py`
compares it with hardware from saved raw.csv rows, never as a single winner.
Per cell (workload, read grant, budget, region size) and seed, it gives first
the coefficient-free differences per READ/WRITE, software minus the cheapest of
line, region and dual (for `software_uncached`, of their `_uncached` modes; for
`software_mixed`, of their `_mixed` modes) and
minus line: messages, memory line reads, memory line writes, directory lookups
and payload bytes, beside software's handoff ops, flushed and invalidated
lines. Then, at the base coefficients, H_sw (software's modeled cycles per
READ/WRITE without the maintenance below), B (the cheapest of those modes),
C_unit (that maintenance per READ/WRITE) and the break-even
k* = (B - H_sw) / C_unit, the multiple of the maintenance coefficients at
which software's modeled cost equals B; k* <= 0 means software has no modeled
lead before maintenance. It reports two charges:

- **Synchronization on every mode** (primary): c_handoff is charged per HANDOFF
  to every mode, since hardware also synchronizes at a handoff, so it cancels
  in k*. k* scales c_flush, c_invalidate and a software-only c_scan per line a
  HANDOFF covers. raw.csv does not record lines covered, so c_scan is priced
  only with a lines-covered file per trace (`--handoff-lines`); without one the
  scan is 0 and any c_scan > 0 lowers k*.
- **Software only** (the earlier charge): C above, all scaled by k*.

and two cost models:

- **Serial** (primary): every message on the requester's path, as in the RTL,
  where an agent completes only after CommitAck.
- **Critical path**: Commit, CommitAck, MemAck and ReleaseAck off the path, a
  bound for a directory whose requester proceeds at the grant, not this
  machine.

k*'s range is given over a joint grid (message, memory and lookup coefficients
each ×0.5, ×1, ×2, the best mode re-picked at each point) and at the coefficient
file's published points (c_handoff 1200; c_flush = c_invalidate = 35 and 50;
link factor k = 3-6, blank for rows saved before the accelerator link counters),
with each coefficient's own break-even value. Seeds are summarized as median
and range. In Cohmeleon's form, each mode's (modeled cycles, memory line reads +
writes) over `software_uncached`'s on the same trace, with c_handoff on every
mode, as geometric means. All of it is modeled and model only.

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
