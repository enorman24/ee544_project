# Metrics v1

Status: the shared diagnostic counters and JSON result format are accepted and
implemented in the line/region C++ model and RTL: operation totals, cache
hits, data and permission misses, demand and release lookups, memory line reads
and writes, invalidations and dirty writebacks by cause, downgrades,
false_invalidated_lines, collateral_downgraded_lines, directory_evictions, and
peak occupancy of the active table. The RTL counters are compared with the
model after every record (`make sim TEST=line_trace`). See
[0004](decisions/0004-region-mode-acceptance.md) for the region acceptance.
tracking_bits is an accepted analytical calculation from the configuration
(see below); it is not emitted by the model. Analysis scripts for it are not
implemented.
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
These run details are stored under `provenance` in model results.
Keep raw integer counters separate from calculated ratios and figures;
see [results](../results/README.md) for what to keep for the report.

## Model result format v1

`model_runner` prints a JSON object: `schema_version` 1, `status` `success`,
`backend` `model`, `mode` `line` or `region`, `measurement_scope` `diagnostics_v2`,
`completed_records`, `configuration` (all 8 effective fields, including the same
mode), and `counters`: the shared integer counters listed above.
`invalidated_lines` and `dirty_writeback_lines` remain nested by `coherence`,
`cache_replacement`, and `directory_replacement`. No cycle or latency fields
and no memory dump. `false_invalidated_lines` and `collateral_downgraded_lines`
are reported as 0 in line mode; eviction and peak counts apply in both modes.

RTL results (decision 0003, the DPI adapter's `dgc_finish`) use
the same object with `backend` `rtl`. After `counters` they add an `rtl` object:
`fairness_bound_cycles` (the protocol's F), `watchdog_cycles` and
`simulation_seed`. The counters must equal the model's for the same run. No
latency fields yet: the latency rules below are still review draft. RTL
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
- its `line_bytes` matches the run configuration; and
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
| cache_data_misses | READ/WRITE initially finds target I, regardless of later retries/stalls |
| cache_permission_misses | Hardware WRITE initially finds S; separate from data misses |
| directory_demand_lookups | Once per accepted GetS/GetM, including one that triggers a split |
| directory_release_lookups | Once per accepted PutS/PutM |
| directory_line_probes / directory_region_probes | Once per associative tag search in the named table |
| split_line_initializations | One per child slot initialized by a successful split |
| replacement_slots_examined | One per candidate slot inspected by free/victim selection |

Classify table probes by demand, release, or split/internal work. A dual demand
may search its region record and then its target line; neither physical work nor
split work is hidden by the logical demand count. Local cache hits cause no
directory demand lookup. Direct updates of an already located entry are not
extra tag probes. Slot iteration is counted separately, not as a tag search.
No software access causes a directory lookup. Counter updates occur on accepted
work, not every stalled cycle; repeated valid cycles are not repeated requests.

## Traffic, data movement, and invalidation

Count messages once per accepted ready/valid transfer, by opcode, source,
destination, and cause. Multicast is one message per destination. ProbeData is
one message per returned dirty line; ProbeDone is separate even for an empty
probe. Also count memory_line_reads and memory_line_writes at accepted memory
requests, and dirty_writeback_lines by cause. A probe return and subsequent
MemWrite are two transfers but one dirty cache line written back.

For comparable logical byte counts, use this explicit reference encoding:
5-bit opcode, 32-bit transaction ID, source and destination each
ceil(log2(A + 2)) bits, 32-bit address, and 1-bit scope. Agent IDs are
0..A-1; directory is A and memory is A+1. Round this common header up to whole
bytes for every message; unused fields are zero. Add B payload bytes for each
data-bearing message. At A=2 the header is 10 bytes.
This is an assumed logical encoding, not a claim about bus wiring or RTL flits.
Future physical-link measurements must be reported separately.

Expose control_bytes and payload_bytes by link and cause, with their sum as
logical_bytes. Cache-to-directory ProbeData and directory-to-memory MemWrite
both contribute payload bytes. Full-line grants on upgrades also contribute.
Software cache/memory traffic uses the same logical header cost. Trace records,
local cache changes, and internal metadata writes are not network messages.

Use causes `coherence`, `cache_replacement`, `directory_replacement`,
`split_replacement`, and `software`. Each transfer has one primary cause;
responses inherit their initiating transaction/probe's cause. Dirty writebacks
caused by split slot reclamation are split_replacement, even though they use
the ordinary eviction mechanism.

Count invalidated_lines.<cause> for each actual valid cache line changed to I,
not for empty probes or an already invalid line. Coherence ProbeI differs from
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

## Split and capacity work

| Counter | Definition |
| --- | --- |
| split_attempts | Qualifying demands at COARSE entries, before capacity decision |
| split_completed | Atomic publications of full child entries and SPLIT marker |
| split_capacity_fallbacks | Attempts handled coarsely because L < R |
| split_reserved_slots_peak | Maximum simultaneous reserved child slots |
| split_victim_entries | Line entries reclaimed to reserve child slots |
| directory_evictions | Reused valid directory entries, by table and cause |
| line_entries_live / region_entries_live | Current valid published entries, including empty-permission entries/markers |
| line_slots_reserved | Current reserved, unpublished slots |
| split_markers_live | Current SPLIT region records |

Save peak occupancy for each table and the peak live-plus-reserved line count.
Line and region modes have one active table, so they report one peak,
`peak_entries_live`.
A reservation that is published stops being reserved; do not double-count it as
both reserved and live. Record coarse regions and SPLIT markers separately within
region occupancy. A retained empty marker still costs a region slot. Expose
latency spent splitting separately in RTL if the implementation supports that
attribution; the functional model reports work counts only.

## Configured metadata storage

Report capacity bits independently of live/peak occupancy. Let W be 32 (address bits),
T_L = W - log2(B), T_R = W - log2(B * R), and p(n) = ceil(log2(n)), with p(1)=0.
For fully associative tables storing full unit-address tags:

- A line slot costs 1 valid + T_L tag + 2 state + A permission bits.
- A region slot costs 1 valid + T_R tag + 1 COARSE/SPLIT bit + 2 state + A
  permission bits. Region-only omits the COARSE/SPLIT bit.
- Each active table has a p(capacity)-bit round-robin pointer.
- Dual split workspace reserves 2 state + A permission + L reservation-bitmap
  + p(E) parent-slot-index + 1 active bits. It is one shared transition record.

Thus provisioned tracking_bits are:

```text
line:   L * (1 + T_L + 2 + A) + p(L)
region: E * (1 + T_R + 2 + A) + p(E)
dual:   L * (1 + T_L + 2 + A) + p(L)
      + E * (1 + T_R + 1 + 2 + A) + p(E)
      + (2 + A + L + p(E) + 1)
software: 0 hardware-directory tracking bits
```

The dual sum includes retained marker capacity, inherited child capacity, and
simultaneous transition metadata. The reservation bitmap covers all line slots.
A region slot is charged its full provisioned width even when used as a marker.

These analytical formulas cover tracking state and split workspace only. Report
cache tags/state/dirty bits, common transaction control/IDs/acknowledgment masks,
and data buffers as separate categories when implementations determine their
sizes. Do not label tracking_bits as total controller area or synthesized area.
Cache data storage is A * cache_lines_per_agent * B * 8 bits; capacity comparisons
hold cache geometry fixed. Occupancy is not provisioned storage.

For the example configuration, tracking_bits are 500 (line), 118 (region), and
645 (dual). These unequal budgets are initial test examples, not evidence of savings.
Equal-entry comparisons must show their resulting bit budgets; equal-budget
sweeps must state an integer-capacity selection rule and actual achieved budgets.

## Latency and software maintenance

RTL operation latency is completion_edge - issue_edge in clock cycles, including
cache lookup, stalls, replacement, splits, and acknowledgments. Define issue as
the edge where the driver/cache request handshake accepts the record, completion
as the edge where the driver accepts its completion. Report count, sum, and max
by operation type, plus total trace cycles from first issue to final completion.
Report driver gaps separately. A functional model leaves cycle fields absent;
do not emit invented zero-cycle latency or mix modeled estimates with RTL cycles.

Software maintenance counters include handoff_ops, software_flush_lines (dirty
producer lines actually written), invalidated_lines.software, and flush payload
bytes B * software_flush_lines. Clean/absent producer lines cause no flush.
Ordinary dirty replacement writes are separate from explicit flushes.

Synchronization/instruction overhead is not implemented by this trace-driven
machine. If estimating software cost, publish units and all coefficients, e.g.
C = handoff_ops * c_handoff + software_flush_lines * c_flush
  + invalidated_lines.software * c_invalidate, with memory-transfer costs stated
as included or added separately. c_handoff must account for the chosen cache
scan/synchronization assumptions. There are no default coefficients. Do not
present maintenance message counts or estimated C as measured instruction time.

## Comparison discipline

Use identical useful operations, handoffs, cache geometry, initial data, and
scheduling for each mode. Report backend explicitly. Compare returned data and
architectural outcomes across modes; traffic and backing-memory state may differ.
Include private uncontended data and same-region/different-line sharing in the
later workload suite, alongside the four proposed synthetic workload patterns.
Never describe synthetic traces as full GEMM or LLM application execution.
