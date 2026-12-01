# Configuration format v1

Status: accepted. Line, region, and dual modes are implemented in the model
and RTL ([0004](decisions/0004-region-mode-acceptance.md),
[0005](decisions/0005-dual-mode-acceptance.md)); software mode is implemented
in the model only ([0007](decisions/0007-realism-pass.md) row 15). The fields
from 0007 are accepted and parsed. The model runs every valid configuration:
any agent count, cache sizes, ways and replacement, and every setting of
`read_grant` and the three protocol options in every hardware mode (in software
mode they are inactive). The RTL accepts the subset in [RTL subset](#rtl-subset). The
two owner bypass fields are accepted in [0008](decisions/0008-owner-bypass.md)
and parsed; the model and the RTL run them. In coarse region mode the same two
fields size the [region buffer](protocol.md#region-buffer), accepted in
[0011](decisions/0011-region-buffer.md); the model and the RTL run it.
`region_entry` is accepted in [0010](decisions/0010-sectored-region.md) and
parsed; the model and the RTL run both values.
`dual_merge`, `dual_pool_entries` and `dual_pool_ways` are accepted in
[0009](decisions/0009-mgd-dual-variant.md) and parsed; the model and the RTL
run every value.
`region_fill` is accepted in [0014](decisions/0014-region-fill.md) for coarse
region mode and parsed; the model runs both values there and the RTL rejects
`region`. The five probe-filter fields (`bypass_resync` to `filter_hashes`) are
accepted in [0012](decisions/0012-probe-filters.md) and parsed; the model runs
every value, and the RTL runs every value except a nonzero
`bypass_filter_bits`, which it rejects.
`hidden_filter_buckets` and `hidden_filter_counter_bits`, the
[non-inclusive line directory](protocol.md#non-inclusive-line-directory)'s
filter, are accepted in [0013](decisions/0013-non-inclusive.md) and parsed;
the model and the RTL run every value.
`dual_pool_index` is accepted in [0015](decisions/0015-hashed-pool-index.md)
and parsed; the model runs both values and the RTL rejects `hash`.
`region_victim_probe` is accepted in
[0016](decisions/0016-region-victim-invalidate.md) and parsed; the model runs
both values and the RTL rejects `region`.
`mode: broadcast` ([0018](decisions/0018-broadcast-mode.md)) is accepted and
parsed; the model runs it and the RTL rejects it.
`accel_coherence` ([0017](decisions/0017-accelerator-coherence.md)) is accepted
and not yet parsed or implemented; it is model only, and the RTL rejects every
value but the off value.
The model and RTL use the same configuration
format. The [example configuration](../configs/default.yml) accompanies the
[protocol](protocol.md) and [trace format](trace-format.md).

## Encoding: flat YAML subset

A run configuration is an ASCII `.yml` file in a strict subset of YAML, so one
small C++ parser serves the model and the DPI adapter, and Python tools can
still read it with PyYAML:

- One `key: value` pair per line: a key of lowercase letters, digits, and
  underscores, then a colon, one or more spaces, and the value. Blank lines and
  whole-line comments whose first non-whitespace character is `#` are allowed.
  LF or CRLF line endings.
- Every line, comments included, is printable ASCII and tabs, as in the
  [trace format](trace-format.md). Rejecting all other bytes also rejects
  Unicode NEL, line separator, and paragraph separator, which YAML readers treat
  as line breaks, so a comment cannot hide a key from one reader but not another.
- A value is either an unsigned decimal integer (no sign, separators, `0x`,
  or exponent; leading zeros are rejected because YAML 1.1 reads them as octal)
  or a bare word of lowercase letters, digits, and underscores that starts with
  a letter. Bare words that YAML treats as booleans or null (`yes`, `no`, `on`,
  `off`, `true`, `false`, `null`, `y`, `n`) are rejected.
- No indentation, nesting, lists, inline comments, quoting, anchors, tags,
  flow syntax, or multiple documents (`---`).

Reject unknown or duplicate keys, missing fields, a value of the wrong kind
(integer versus word), and unsupported values. All fields below are required.
Multi-run experiment definitions (sweeps) may use full YAML, but only Python
tooling reads them; the runner expands each run into one flat configuration
in this subset, which is what the model and RTL consume.

## Fields

| Field | Meaning and allowed value |
| --- | --- |
| mode | `line`, `region`, `dual`, `software`, or `broadcast` (no directory: every demand probes every other agent; see [broadcast mode](protocol.md#broadcast-mode); model only) |
| memory_bytes | Power of two, at most 2^31, divisible by region size |
| line_bytes | Power of two, at least 8 and no larger than memory |
| region_lines | Positive power of two; region bytes must fit memory |
| agent_count | A, 2 through 16. Trace agents are 0..A-1 |
| cpu_agents | 1 through A. Agents 0..cpu_agents-1 are CPUs, the rest accelerators. Roles set only cache sizes, labels, and the agents `accel_coherence` applies to |
| cpu_cache_lines | Positive integer: lines in each CPU cache |
| accel_cache_lines | Positive integer: lines in each accelerator cache; unused when cpu_agents = A or under `accel_coherence: uncached`, but still validated |
| cache_ways | Positive ways of every cache; `cpu_cache_lines` and `accel_cache_lines` must each be a multiple |
| directory_line_entries | Positive integer L; inactive in region/software modes |
| directory_line_ways | Positive ways of the line table; L must be a multiple |
| directory_region_entries | Positive integer E; inactive in line/software modes |
| directory_region_ways | Positive ways of the region table; E must be a multiple |
| replacement | `round_robin` or `tree_plru`, for every cache and table; see the [protocol](protocol.md#capacity-and-replacement). `tree_plru` requires every ways field to be a power of two |
| read_grant | `shared` (a GetS that finds no entry gets GrantS) or `exclusive` (GrantM, like MESI's E state); see the [protocol](protocol.md#demand-transitions). Inactive in software mode |
| dirty_transfer | `memory`: dirty data reaches another cache through memory (probe writeback, then a memory read). `forward`: a holder whose target line is dirty sends it straight to the requester in FwdData, which replaces the grant; for a GetS the holder also writes the line to memory. See [direct forwarding](protocol.md#direct-forwarding). Inactive in software mode |
| upgrade_grant | `data`: a write to an S line sends GetM and gets GrantM with a full line read from memory. `permission`: it sends Upgrade and gets GrantM without data, keeping its own bytes. See [upgrades without data](protocol.md#upgrades-without-data). Inactive in software mode |
| clean_eviction | `notify`: every replacement sends PutS or PutM, so registration is exact (a [hidden copy](protocol.md#hidden-copies-and-the-filter) is counted instead). `silent`: a clean victim is dropped without a message (dirty victims still send PutM), so registration is covering and probes may find nothing. See [silent clean evictions](protocol.md#silent-clean-evictions). Inactive in software mode |
| owner_bypass_entries | 0 (off), or a positive multiple of `owner_bypass_ways`: entries in each agent's table of the [owner bypass](protocol.md#owner-bypass) in dual mode, and of the [region buffer](protocol.md#region-buffer) in region mode with `region_entry: coarse`. Inactive in other modes and with sectored entries |
| owner_bypass_ways | Positive ways of each bypass table; a power of two under `tree_plru`, like every ways field |
| region_entry | `coarse` (off: one state and one mask for the region) or `sectored` (an M bit and a sharer mask for each line; see [sectored region entries](protocol.md#sectored-region-entries)). Inactive outside region mode |
| dual_merge | `none` (off) or `lazy`: a replaced line entry whose only sharer owns the region folds back into the region entry without a probe; see [lazy merge](protocol.md#lazy-merge). Inactive outside dual mode |
| dual_pool_entries | 0 (off: a line table and a region table), or a positive multiple of `dual_pool_ways`: the P slots of the [shared pool](protocol.md#shared-pool) that holds both entry types. With the pool on, `directory_line_*` and `directory_region_*` are inactive in dual mode. Inactive outside dual mode |
| dual_pool_ways | Positive ways of the pool; at least 2 when `dual_pool_entries` is not 0; a power of two under `tree_plru`, like every ways field |
| dual_pool_index | `modulo` (off: a unit goes in set (unit number) mod S) or `hash`: the pool's [hashed index](protocol.md#pool-index). Active in dual mode with `dual_pool_entries` > 0, where `hash` requires the pool's set count S = `dual_pool_entries` / `dual_pool_ways` to be a power of two. Validated but inactive elsewhere. Model only |
| region_victim_probe | `per_line` (off: a dual region victim gets one LINE ProbeI per present line) or `region`: one masked REGION ProbeI per victim; see the [region victim probe](protocol.md#dual-region-victim-probe). Active in dual mode, with two tables or the pool, where `region` requires `owner_bypass_entries: 0`. Validated but inactive elsewhere. Model only |
| region_fill | `none` (off) or `region`: a region grant also brings the region's other lines the requester lacks into its cache; see [region fill](protocol.md#region-fill). Active in region mode with `region_entry: coarse`. Dual mode rejects `region`, since fill there is not specified yet ([0014](decisions/0014-region-fill.md) row 6). Inactive in line and software modes and with sectored entries. Model only |
| bypass_resync | `none` (off) or `held_mask`: when a split revokes a grant, the owner's ProbeDone reports the lines it holds and the region entry's presence becomes exact; see the [resync](protocol.md#resync-at-revocation). Inactive outside dual mode with `owner_bypass_entries` > 0 |
| bypass_filter_bits | 0 (off), or a power of two up to 2^24: bits of each agent's [bypassed-line filter](protocol.md#bypassed-line-filter), which lets a split of a revoked entry skip a probe the filter proves empty. Model only. Inactive outside dual mode with `owner_bypass_entries` > 0 |
| split_filter_bits | 0 (off), or a power of two up to 2^24: bits of the [recently-split filter](protocol.md#recently-split-filter), which refuses grants in regions a split recently revoked. Inactive outside dual mode with `owner_bypass_entries` > 0 |
| split_filter_period | Positive integer, at most 2^32 - 1: demand Commits between clears of the recently-split filter. Used only when `split_filter_bits` is active and not 0 |
| filter_hashes | 1 or 2: [H3 hashes](protocol.md#filter-hash) per filter, the same for both filters. Used only when a filter is active and not 0 |
| hidden_filter_buckets | 0 (off), or a power of two from 1 to 65,536: the counters of the [non-inclusive line directory](protocol.md#non-inclusive-line-directory)'s filter, in line mode and dual mode's line entries. When not 0 in line or dual mode it requires `clean_eviction: notify`, and in dual mode also `owner_bypass_entries: 0` and `region_fill: none` (line mode accepts any value of both, which are inactive there). Inactive in region mode (coarse or sectored, the region buffer included) and software mode, where it requires nothing of other fields |
| hidden_filter_counter_bits | 1 through 8: the width of each filter counter. Used only when `hidden_filter_buckets` is active and not 0 |
| accel_coherence | `tracked` (off: every agent's cache is tracked), `uncached` (accelerators have no cache and send ReadNC and WriteNC) or `self_invalidate` (accelerators have write-through, no-write-allocate caches that the directory does not track and that drop their lines at a HANDOFF to them); see [untracked accelerators](protocol.md#untracked-accelerators). A value other than `tracked` requires `cpu_agents` < `agent_count`, and, in every mode, the off value of each of `owner_bypass_entries` (0: the owner bypass and the region buffer), `bypass_resync`, `bypass_filter_bits`, `split_filter_bits`, `hidden_filter_buckets`, `region_fill` and `region_entry` (`coarse`); the runner rejects it with `--cxl-traffic`. Active in line and region mode. Dual mode rejects any value but `tracked`. In software mode `uncached` is non-coherent DMA and `self_invalidate` is rejected; broadcast mode rejects any value but `tracked`. Model only |
| seed | Integer 0 through 2^32 - 1 for reproducible randomized stimuli |

The 2^31 cap keeps addresses and HANDOFF byte counts in 32 bits. A table or
cache with W ways and N entries has N / W sets; one set is fully associative.
Software mode uses the cache fields and `replacement`; every directory field,
`read_grant`, and the three protocol options are inactive there. Broadcast
mode uses the cache fields, `replacement`, `read_grant`, `dirty_transfer` and
`upgrade_grant`. The four directory size and way fields, `clean_eviction` and
`dual_pool_index` are inactive there, and `region_lines` tracks nothing (the
[oracle counters](metrics.md#oracle-counters) still read it). These are input
errors with broadcast mode, naming the field: `owner_bypass_entries` > 0,
`region_entry: sectored`, `dual_merge: lazy`, `dual_pool_entries` > 0,
`region_victim_probe: region`, `region_fill: region`,
`bypass_resync: held_mask`, a nonzero `bypass_filter_bits`,
`split_filter_bits` or `hidden_filter_buckets`, `accel_coherence` other than
`tracked`, and the runner's `--cxl-traffic`. Inactive fields are still
validated.

Values that reproduce the two-agent, fully associative behavior:
`agent_count: 2`, `cpu_agents: 1`, equal `cpu_cache_lines` and
`accel_cache_lines`, each ways field equal to its entries (so one set),
`round_robin`, `memory`, `data`, `notify`, the owner bypass off
(`owner_bypass_entries: 0`, `owner_bypass_ways: 1`), `region_entry: coarse`, and
the dual variant off (`dual_merge: none`, `dual_pool_entries: 0`,
`dual_pool_ways: 1`), `region_fill: none`, and the probe filters off
(`bypass_resync: none`, `bypass_filter_bits: 0`, `split_filter_bits: 0`,
`split_filter_period: 1`, `filter_hashes: 2`), the non-inclusive filter
off (`hidden_filter_buckets: 0`, `hidden_filter_counter_bits: 4`),
`dual_pool_index: modulo`, `region_victim_probe: per_line`, and
`accel_coherence: tracked`. Every file in
[configs/](../configs/README.md) uses them except the ones listed there for
more agents, sets, `tree_plru`, differing cache sizes, and each protocol option.

### RTL subset

The RTL configuration package generator (`dgc_cfg_sv`) and the DPI adapter
(`dgc_open`) reject, naming the field, the configurations outside the RTL
subset: software and broadcast mode; in every mode, `region_fill: region`, a
nonzero `bypass_filter_bits`, `dual_pool_index: hash`,
`region_victim_probe: region` and `accel_coherence` other than `tracked`
([0012](decisions/0012-probe-filters.md), [0014](decisions/0014-region-fill.md),
[0015](decisions/0015-hashed-pool-index.md)-[0018](decisions/0018-broadcast-mode.md)).
Every `agent_count`, cache size, ways field, `replacement`
value, `read_grant`, `dirty_transfer`, `upgrade_grant`, `clean_eviction` and `region_entry`
setting runs, with each cache at its role's size. RTL tests may use
non-power-of-two set counts ([protocol](protocol.md#capacity-and-replacement)).
Software and broadcast mode, the region fill, the bypassed-line filter, the
hashed pool index, the region victim probe and untracked accelerators stay
model only.
Dual mode's lazy merge and shared pool run, with every `dual_merge`, `dual_pool_entries` and `dual_pool_ways` setting
([0009](decisions/0009-mgd-dual-variant.md)), as does the dual-mode owner bypass
with any `owner_bypass_entries` ([0008](decisions/0008-owner-bypass.md)), its
resync, and its recently-split filter with any valid `split_filter_bits`,
`split_filter_period` and `filter_hashes` ([0012](decisions/0012-probe-filters.md)),
and coarse region mode's region buffer ([0011](decisions/0011-region-buffer.md)).
The non-inclusive filter runs in line mode and in dual mode's line entries,
with any valid `hidden_filter_buckets` and `hidden_filter_counter_bits`
([0013](decisions/0013-non-inclusive.md)).

## Fixed values

These hold in every run, so they are constants in the code rather than fields
(`dgc_pkg`, and the protocol for the rest): 32-bit byte addresses, globally
serial scheduling, and memory that starts at zero. Making one configurable, as
concurrent scheduling would, adds it back as a field in the same change.

Inactive capacity fields remain in the configuration but contribute zero storage
in that mode. Do not instantiate inactive tables in area comparisons. A dual
split needs one line slot, so any positive L is legal; in a pool it also
keeps the region entry it splits, hence the two ways. Every address and
access endpoint must fit memory_bytes. Save the complete effective
configuration with each run; never silently substitute for an invalid one.

The example uses 64-byte lines, four lines per region, two agents with eight
cache lines each, 16 line slots, four region slots, and 64 KiB of memory. These
sizes are for initial testing, not an equal-storage comparison. To use the test
trace in another model mode, change only `mode`; all five modes can run.

Record whether the run used the model or RTL, hashes of the source and trace,
tool versions, and the command with the result (see [metrics](metrics.md#measurement-interval-and-run-details)).
Any timing estimate must supply its own cost model;
there is no implicit cycle or software-instruction cost here. RTL results also
record the simulation seed, fairness bound, and watchdog.
