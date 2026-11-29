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
and parsed; the RTL rejects a nonzero `owner_bypass_entries`.
`region_entry` is accepted in [0010](decisions/0010-sectored-region.md) and
parsed; the model runs both values and the RTL rejects `sectored`.
`dual_merge`, `dual_pool_entries` and `dual_pool_ways` are accepted in
[0009](decisions/0009-mgd-dual-variant.md) and parsed; the model runs every
value and the RTL rejects `lazy` and a nonzero `dual_pool_entries`.
The model and RTL use the same configuration
format. The [example configuration](../configs/default.yml) accompanies the
[protocol](protocol.md) and [trace format](trace-format.md).

## Encoding: flat YAML subset

A run configuration is a UTF-8 `.yml` file in a strict subset of YAML, so one
small C++ parser serves the model and the DPI adapter, and Python tools can
still read it with PyYAML:

- One `key: value` pair per line: a key of lowercase letters, digits, and
  underscores, then a colon, one or more spaces, and the value. Blank lines and
  whole-line comments whose first non-whitespace character is `#` are allowed.
  LF or CRLF line endings.
- Comment text must use YAML-printable UTF-8. Unicode NEL, line separator, and
  paragraph separator are rejected: YAML readers treat them as line breaks,
  whereas this subset permits only LF/CRLF. This prevents a comment from hiding
  a configuration key from one reader but not another.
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
| mode | `line`, `region`, `dual`, or `software` |
| memory_bytes | Power of two, at most 2^31, divisible by region size |
| line_bytes | Power of two, at least 8 and no larger than memory |
| region_lines | Positive power of two; region bytes must fit memory |
| agent_count | A, 2 through 16. Trace agents are 0..A-1 |
| cpu_agents | 1 through A. Agents 0..cpu_agents-1 are CPUs, the rest accelerators. Roles set only cache sizes and labels |
| cpu_cache_lines | Positive integer: lines in each CPU cache |
| accel_cache_lines | Positive integer: lines in each accelerator cache; unused when cpu_agents = A, but still validated |
| cache_ways | Positive ways of every cache; `cpu_cache_lines` and `accel_cache_lines` must each be a multiple |
| directory_line_entries | Positive integer L; inactive in region/software modes |
| directory_line_ways | Positive ways of the line table; L must be a multiple |
| directory_region_entries | Positive integer E; inactive in line/software modes |
| directory_region_ways | Positive ways of the region table; E must be a multiple |
| replacement | `round_robin` or `tree_plru`, for every cache and table; see the [protocol](protocol.md#capacity-and-replacement). `tree_plru` requires every ways field to be a power of two |
| read_grant | `shared` (a GetS that finds no entry gets GrantS) or `exclusive` (GrantM, like MESI's E state); see the [protocol](protocol.md#demand-transitions). Inactive in software mode |
| dirty_transfer | `memory`: dirty data reaches another cache through memory (probe writeback, then a memory read). `forward`: a holder whose target line is dirty sends it straight to the requester in FwdData, which replaces the grant; for a GetS the holder also writes the line to memory. See [direct forwarding](protocol.md#direct-forwarding). Inactive in software mode |
| upgrade_grant | `data`: a write to an S line sends GetM and gets GrantM with a full line read from memory. `permission`: it sends Upgrade and gets GrantM without data, keeping its own bytes. See [upgrades without data](protocol.md#upgrades-without-data). Inactive in software mode |
| clean_eviction | `notify`: every replacement sends PutS or PutM, so registration is exact. `silent`: a clean victim is dropped without a message (dirty victims still send PutM), so registration is covering and probes may find nothing. See [silent clean evictions](protocol.md#silent-clean-evictions). Inactive in software mode |
| owner_bypass_entries | 0 (off), or a positive multiple of `owner_bypass_ways`: entries in each agent's table of the [owner bypass](protocol.md#owner-bypass). Inactive outside dual mode |
| owner_bypass_ways | Positive ways of each bypass table; a power of two under `tree_plru`, like every ways field |
| region_entry | `coarse` (off: one state and one mask for the region) or `sectored` (an M bit and a sharer mask for each line; see [sectored region entries](protocol.md#sectored-region-entries)). Inactive outside region mode |
| dual_merge | `none` (off) or `lazy`: a replaced line entry whose only sharer owns the region folds back into the region entry without a probe; see [lazy merge](protocol.md#lazy-merge). Inactive outside dual mode |
| dual_pool_entries | 0 (off: a line table and a region table), or a positive multiple of `dual_pool_ways`: the P slots of the [shared pool](protocol.md#shared-pool) that holds both entry types. With the pool on, `directory_line_*` and `directory_region_*` are inactive in dual mode. Inactive outside dual mode |
| dual_pool_ways | Positive ways of the pool; at least 2 when `dual_pool_entries` is not 0; a power of two under `tree_plru`, like every ways field |
| seed | Integer 0 through 2^32 - 1 for reproducible randomized stimuli |

The 2^31 cap keeps addresses and HANDOFF byte counts in 32 bits. A table or
cache with W ways and N entries has N / W sets; one set is fully associative.
Software mode uses the cache fields and `replacement`; every directory field,
`read_grant`, and the three protocol options are inactive there. Inactive fields are still
validated.

Values that reproduce the two-agent, fully associative behavior:
`agent_count: 2`, `cpu_agents: 1`, equal `cpu_cache_lines` and
`accel_cache_lines`, each ways field equal to its entries (so one set),
`round_robin`, `memory`, `data`, `notify`, the owner bypass off
(`owner_bypass_entries: 0`, `owner_bypass_ways: 1`), `region_entry: coarse`, and
the dual variant off (`dual_merge: none`, `dual_pool_entries: 0`,
`dual_pool_ways: 1`). Every file in
[configs/](../configs/README.md) uses them except the ones listed there for
more agents, sets, `tree_plru`, differing cache sizes, and each protocol option.

### RTL subset

The RTL configuration package generator (`dgc_cfg_sv`) and the DPI adapter
(`dgc_open`) reject, naming the field, any configuration outside line, region
and dual mode, `clean_eviction: notify`, and `owner_bypass_entries: 0`. Every `agent_count`, cache size, ways field, `replacement`
value, `read_grant`, `dirty_transfer` and `upgrade_grant` setting runs, with
each cache at its role's size. RTL tests use
power-of-two set counts ([protocol](protocol.md#capacity-and-replacement)).
`silent`, software mode and the owner bypass stay model only. So does
`region_entry: sectored` ([0010](decisions/0010-sectored-region.md)): both
tools reject it, naming the field, and accept `coarse`. They likewise reject
`dual_merge: lazy` and a nonzero `dual_pool_entries`
([0009](decisions/0009-mgd-dual-variant.md)).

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
trace in another model mode, change only `mode`; all four modes can run.

Record whether the run used the model or RTL, hashes of the source and trace,
tool versions, and the command with the result (see [metrics](metrics.md#measurement-interval-and-run-details)).
Any timing estimate must supply its own cost model;
there is no implicit cycle or software-instruction cost here. RTL results also
record the simulation seed, fairness bound, and watchdog.
