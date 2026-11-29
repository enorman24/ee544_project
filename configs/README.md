# Experiment configurations

[default.yml](default.yml) is the small configuration used for initial testing
and the [handoff trace](../workloads/tests/README.md). Its fields and bounds
are defined in [configuration.md](../docs/configuration.md). The others are
grouped by mode in `line/`, `region/`, `dual/`, and `software/`; `workloads/`
holds the configurations for the generated small and headline presets, and
`experiments/` the `make compare` sweeps. File names keep the mode prefix, so a
name alone says which mode it is.
[line-evict.yml](line/line-evict.yml) goes with the line-mode eviction test trace:
2 cache slots per agent and 2 directory entries.
[line-pressure.yml](line/line-pressure.yml), with 3 cache slots and 5 directory
entries, replays the tiny presets under `make rtl-test`, so that they also
exercise cache releases and directory replacement. The same tiny preset traces,
generated with `default.yml`, are also replayed on `region-default.yml` and
`region-evict.yml`.
[workloads-small.yml](workloads/workloads-small.yml) is for the generated small presets.
[workloads-small-plru.yml](workloads/workloads-small-plru.yml) is the same with `tree_plru` and 4-way directory tables, the base of `workloads-v2.yml`.
[workloads-headline.yml](workloads/workloads-headline.yml) is for the generated headline presets:
5 agents (4 CPUs with 4096-line caches, 1 accelerator with 16384 lines), 8-way caches,
16-way tables, `tree_plru`, regions of 16 lines, 16 MiB of memory. It runs in the model only.
[region-default.yml](region/region-default.yml) is `default.yml` in region mode, for the
region test traces. [region-evict.yml](region/region-evict.yml), with 2 cache slots and
2 region entries, forces cache releases and region table replacement.
[region-one-slot.yml](region/region-one-slot.yml) (1 cache slot, 1 region entry),
[region-one-entry.yml](region/region-one-entry.yml) (1 region entry), and the
one-line-region [region-r1-one-slot.yml](region/region-r1-one-slot.yml) and
[region-r1-evict.yml](region/region-r1-evict.yml) each go with the test trace their
header comment names. These
configs run in the model and the RTL with the hand-calculated expectations in
the test traces.
[dual-default.yml](dual/dual-default.yml) is `default.yml` in dual mode, for the dual
test traces and for replaying the line and region test traces in dual mode. Three
variants change one field and run in the model and the RTL:
[dual-small-l.yml](dual/dual-small-l.yml) (1 line entry) forces split replacement,
[dual-small-e.yml](dual/dual-small-e.yml) (1 region entry) forces region replacement
with surviving line entries, and [dual-one-slot.yml](dual/dual-one-slot.yml) (1 cache
slot) forces the owner's release.

[software-default.yml](software/software-default.yml) and [software-evict.yml](software/software-evict.yml)
are `default.yml` and `line-evict.yml` in software mode, for the
[software test traces](../workloads/tests/README.md#software-mode). They run in
the model only.

Every config but `workloads-headline.yml`, `workloads-small-plru.yml`, the fifteen listed next, the six 4-agent
configs after them, and the fourteen protocol-option configs below has two agents (one CPU and one accelerator)
with equal cache sizes, each ways field equal to its entries (one set, fully associative),
`round_robin`, `memory`, `data`, and `notify`: the values that reproduce the
behavior before [0007](../docs/decisions/0007-realism-pass.md) (see
[configuration](../docs/configuration.md#fields)). Every config has the owner
bypass off (`owner_bypass_entries: 0`, `owner_bypass_ways: 1`), coarse region
entries (`region_entry: coarse`) and the dual variant off (`dual_merge: none`,
`dual_pool_entries: 0`, `dual_pool_ways: 1`); the model tests set the bypass test traces'
tables, the sectored ones' `region_entry: sectored`, and the dual variant traces'
merge and pool. A "cache slot" count below sets
`cpu_cache_lines`, `accel_cache_lines`, and `cache_ways` together.

These go with the test traces under
[Agents, sets and replacement](../workloads/tests/README.md#agents-sets-and-replacement)
and run in the model and the RTL (`make rtl-test`):

- `{line,region,dual}-sets-rr.yml`: `default.yml` with 2-way caches of 8 lines
  (4 sets), an 8-entry 2-way line table (4 sets) and a 4-entry 2-way region table
  (2 sets), `round_robin`; `{line,region,dual}-sets-plru.yml` are the same with
  `tree_plru` ([line](line/line-sets-rr.yml), [region](region/region-sets-rr.yml),
  [dual](dual/dual-sets-rr.yml); [line](line/line-sets-plru.yml),
  [region](region/region-sets-plru.yml), [dual](dual/dual-sets-plru.yml)).
- `{line,region,dual}-sets-a4.yml`: 4 agents, `cpu_agents: 2`, 4-way caches of 8
  (CPU) and 16 (accelerator) lines, a 16-entry 4-way line table, an 8-entry
  4-way region table, `tree_plru` ([line](line/line-sets-a4.yml),
  [region](region/region-sets-a4.yml), [dual](dual/dual-sets-a4.yml)).
- `{line,region,dual}-deep-a4.yml`: `*-sets-a4.yml` with 8-way caches, a 16-way
  line table, an 8-way region table (one set each; accelerator caches two sets)
  and 2-line regions, so the trees have 7 and 15 nodes; for `make rtl-test`, no
  test trace ([line](line/line-deep-a4.yml), [region](region/region-deep-a4.yml),
  [dual](dual/dual-deep-a4.yml)).
- [line-cache-sizes.yml](line/line-cache-sizes.yml): `default.yml` with a 2-line CPU
  cache and a 4-line accelerator cache, both 2-way.
- [region-sets-a4-evict.yml](region/region-sets-a4-evict.yml) and
  [dual-sets-a4-evict.yml](dual/dual-sets-a4-evict.yml): `region-sets-a4.yml` and
  `dual-sets-a4.yml` with 2-line regions, so the 4-agent tiny `random` preset
  overflows both sets of the 4-way region table (for `make rtl-test`; no test trace).

These run in the model and the RTL (`make rtl-test`) with four agents, 0 and 1
CPUs and 2 and 3 accelerators. Each is the config named with only
`agent_count: 4` and `cpu_agents: 2` changed, so every cache keeps one size
and one set.

- [line-a4.yml](line/line-a4.yml), [region-a4.yml](region/region-a4.yml) and
  [dual-a4.yml](dual/dual-a4.yml), from `default.yml`, `region-default.yml` and
  `dual-default.yml`: the three-sharers test trace and the 4-agent tiny presets.
- [line-evict-a4.yml](line/line-evict-a4.yml), [region-evict-a4.yml](region/region-evict-a4.yml)
  and [dual-small-l-a4.yml](dual/dual-small-l-a4.yml), from `line-evict.yml`,
  `region-evict.yml` and `dual-small-l.yml`: the 4-agent `random` stress preset.

These change one protocol option of `default.yml`, `region-default.yml` or
`dual-default.yml` and go with the test traces under
[Protocol options](../workloads/tests/README.md#protocol-options). The forward
and permission configs run in the model and the RTL (`make rtl-test`); the
silent ones run in the model only, because the RTL rejects `clean_eviction:
silent`:

- `{line,region,dual}-forward.yml`: `dirty_transfer: forward`
  ([line](line/line-forward.yml), [region](region/region-forward.yml),
  [dual](dual/dual-forward.yml)).
- `{line,region,dual}-permission.yml`: `upgrade_grant: permission`
  ([line](line/line-permission.yml), [region](region/region-permission.yml),
  [dual](dual/dual-permission.yml)).
- `{line,region,dual}-silent.yml`: `clean_eviction: silent`, with 2 cache slots
  ([line](line/line-silent.yml), [region](region/region-silent.yml),
  [dual](dual/dual-silent.yml)).

Three more combine options for the traces
[silent-then-write-v1](../workloads/tests/README.md#a-write-to-a-silently-evicted-line)
and [dual-upgrade-stale-v1](../workloads/tests/README.md#an-upgrade-with-a-stale-sharer):
`{line,region,dual}-silent-perm.yml` are the `-silent.yml` configs (2 cache
slots) with `upgrade_grant: permission` ([line](line/line-silent-perm.yml),
[region](region/region-silent-perm.yml), [dual](dual/dual-silent-perm.yml)).

Two set-associative configs add `upgrade_grant: permission`, so an Upgrade's
replacement touch decides a later victim:
[line-sets-plru-perm.yml](line/line-sets-plru-perm.yml) (`line-sets-plru.yml`, for
[upgrade-touch-v1](../workloads/tests/README.md#an-upgrades-touch-and-kept-bytes))
and [dual-sets-plru-perm.yml](dual/dual-sets-plru-perm.yml) (`dual-sets-plru.yml`,
for [dual-upgrade-touch-v1](../workloads/tests/README.md#a-dual-upgrades-region-entry-touch)).
Both run in the model and the RTL.

Every config sets `read_grant`. The ones above use `shared`, except
`workloads-headline.yml` (`exclusive`). Six configs change
only that field to `exclusive`, for the exclusive read grant
([0006](../docs/decisions/0006-exclusive-read-grant.md)):

- [line-exclusive.yml](line/line-exclusive.yml) from `default.yml`,
  [region-exclusive.yml](region/region-exclusive.yml) from `region-default.yml`, and
  [dual-exclusive.yml](dual/dual-exclusive.yml) from `dual-default.yml`. They go
  with the `exclusive-*` test traces, and `make rtl-test` replays the existing
  test traces and tiny presets on them.
- [line-evict-exclusive.yml](line/line-evict-exclusive.yml),
  [region-evict-exclusive.yml](region/region-evict-exclusive.yml), and
  [dual-small-l-exclusive.yml](dual/dual-small-l-exclusive.yml) from the configs
  without the suffix, for the `random` stress preset.

## Experiments

`experiments/` holds multi-run definitions in full YAML. Only
[scripts/compare_modes.py](../scripts/compare_modes.py) reads them (`make compare`);
it expands each into flat run configurations under `runs/compare/<name>/configs/`,
so these files are not run configurations. Keys: `base_config` (geometry, agents,
and the capacity values that inactive tables keep), `workloads` (preset names),
`seeds`, `modes` (`line`, `region`, `dual`, `software`, `region_sectored`, region
mode with [sectored entries](../docs/metrics.md#sectored-region-storage), and `dual_merge`,
`dual_pool` and `dual_pool_merge`, dual mode with the
[lazy merge or shared pool](../docs/metrics.md#dual-variant-storage)), `read_grants`, `budgets`
(labels mapped to positive factors), `full_check_every` (how often the model runs
its full check; saved in each result), and optionally `sufficient_threshold` (default
0.05), `owner_bypass_entries` and `owner_bypass_ways` (default 0 and 1: each
agent's table for the modes `dual_bypass` and `dual_bypass_charged`, dual mode with
the [owner bypass](../docs/metrics.md#owner-bypass-storage), which need a table), and
`dual_line_shares` (default none: whole percentages, each adding a fixed-split mode
`dual_line<p>`). A factor sizes line mode's table from all agents' cached lines and sets the
budget every directory mode gets; software mode runs once per workload and seed,
without a budget or read grant ([storage budgets](../docs/metrics.md#storage-budgets),
[comparison summaries](../docs/metrics.md#comparison-summaries)). The base config may
have any agent count and cache sizes; `compare_modes` keeps the ways of a
set-associative base table. The achieved bits are saved with every run. The optional
boolean `cxl_traffic` enables [modeled CXL.cache metrics](../docs/metrics.md#modeled-cxlcache-traffic)
in line and dual modes.

- [mode-compare.yml](experiments/mode-compare.yml): the nine `-small` workloads on
  [workloads-small.yml](workloads/workloads-small.yml), three modes, both read grants, budgets
  `full` (factor 1: L = 128, every cached line) and `half` (factor 0.5: L = 64), seeds
  1 to 3: 324 runs. Two of the workloads are variants of `bulk_shared-small`
  (`interleave_lines` 0) and `flag_queue-small` (`separate_control` 1).
- [mode-compare-tiny.yml](experiments/mode-compare-tiny.yml): the seven tiny
  presets on [default.yml](default.yml), one seed: 84 runs, for a quick end-to-end
  check.
- [workloads-v2.yml](experiments/workloads-v2.yml): the six reach and coherence
  `-small` presets ([generators](../workloads/generators/README.md#reach-and-coherence-patterns)),
  `flag_queue-small`, `read_shared-small`, and `handoff-small` as a control that
  favors software, on [workloads-small-plru.yml](workloads/workloads-small-plru.yml);
  line, region, dual and software modes, the exclusive read grant, budget factors 2,
  1, 0.5, 0.25 and 0.125 (`x2` to `x0.125`), seeds 1 to 3: 432 runs. The six new
  presets hand over whole structures (`structure_handoffs: 1`); the other three
  hand over exactly the lines another agent wrote, as an ideal software would.
- [workloads-v2-bypass.yml](experiments/workloads-v2-bypass.yml): `workloads-v2.yml`'s
  workloads, seeds and grant in modes `dual`, `dual_bypass` and `dual_bypass_charged`,
  with 16-entry 4-way bypass tables (each agent's 64-line cache holds at most 16 whole
  regions) and budgets x2, x1 and x0.5, the ones where the charged tables fit: 243 runs.
- [agents4-tiny.yml](experiments/agents4-tiny.yml): the five reach and coherence
  tiny presets on four agents with unequal caches
  ([line-sets-a4.yml](line/line-sets-a4.yml): 2 CPUs with 8 lines and 2 accelerators
  with 16, so 48 cached lines), four modes, the exclusive grant, factors 2 to 0.25,
  seeds 1 to 3: 195 runs. At 0.125 dual mode would not fit one 4-way line set.
- [workloads-v2-sectored.yml](experiments/workloads-v2-sectored.yml) and
  [agents4-tiny-sectored.yml](experiments/agents4-tiny-sectored.yml): the workloads,
  seeds, grant and budgets of their parents in modes `line`, `region`,
  `region_sectored` and `dual` ([0010](../docs/decisions/0010-sectored-region.md)):
  540 and 240 runs.
- [workloads-v2-variant.yml](experiments/workloads-v2-variant.yml): `workloads-v2.yml`'s
  workloads, seeds and grant in modes `line`, `dual`, `dual_merge`, `dual_pool` and
  `dual_pool_merge`, with `dual_line_shares: [25, 75]`
  ([0009](../docs/decisions/0009-mgd-dual-variant.md)), budgets x2 to x0.25, the ones
  where every mode fits a set: 756 runs.
- [cxl-cache.yml](experiments/cxl-cache.yml) compares line and dual modes on
  the tiny and small handoff and bulk-sharing workloads at both directory
  budgets. Run `make compare COMPARE_EXPERIMENT=configs/experiments/cxl-cache.yml`.
- [latency-coefficients.yml](experiments/latency-coefficients.yml): the coefficient sets
  `make latency-estimate` applies to saved results (`LATENCY_COEFFICIENTS=`).

For what to save with each experiment, see [metrics.md](../docs/metrics.md#measurement-interval-and-run-details).
