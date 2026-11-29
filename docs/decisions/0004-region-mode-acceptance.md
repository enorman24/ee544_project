# 0004 — Region-only mode acceptance

Date: 2026-11-08. Status: accepted for region-only mode (Elliot) and implemented
in the model and RTL. Dual-grain splits were accepted by
[0005](0005-dual-mode-acceptance.md) (SPLIT markers superseded); the software
baseline, modeled latency, and traffic byte counts by
[0007](0007-realism-pass.md) rows 15, 12, and 9. Only latency measured in RTL
cycles is still a draft ([metrics](../metrics.md#latency-and-software-maintenance)).

## Decision

Elliot accepted the region-only rules of [the protocol](../protocol.md) and
[metrics](../metrics.md), reviewed one topic at a time. The rule text lives in
those documents; this record gives the reasons and the alternatives.

| Topic | Decision | Alternatives considered |
| --- | --- | --- |
| Region entry | One entry per aligned region of R lines, with U/S/M state and an agent mask; no per-line presence or dirty bits. Caches stay line-granular | R presence bits per entry: blurs region mode into a hybrid |
| Region-wide probes | Line-mode transitions with the region as the unit; ProbeS/ProbeI act on every cached line of the region | Probing only the target: the new state would misstate other lines' permissions |
| Upgrade promotion | On GrantM for a region the requester held in S, its other S lines there become M, clean | No promotion: needs S-under-M states and an owner upgrade transition. Invalidating them instead: self-inflicted invalidations distort the metric |
| Missing lines | Every missing line needs a directory request; the region's M owner gets GrantM, even for GetS, with no probes | A cache-side region table that skips the directory (Cantin et al.): a scope increase, and saves only a tag search here because memory sits behind the directory. A possible stretch goal |
| Releases (**changed from the proposed text**) | PutS/PutM carry a "last line in region" bit; on it the directory removes the releaser from the mask and frees the entry when the mask empties | Keeping every registration: stale holders add empty probes and dead entries, mixing time imprecision into a granularity comparison. A Bloom or counting filter: approximates what the cache knows exactly |
| Region table capacity | E slots, round-robin with its own pointer, inclusive replacement by region ProbeI | Non-inclusive directory (needs broadcast); LRU (round-robin is fixed across modes for fairness) |
| Metrics | Add `false_invalidated_lines`, `collateral_downgraded_lines`, `directory_evictions`, and peak occupancy of the active table; one counter set for line and region results | Separate region-only result format: every comparison would merge two formats |
| Verification | Region-form invariants plus exact registration; per-record model/RTL comparison and the unchanged byte scoreboard; directed tests below | — |

## Consequences

- **Model:** a region table and region-scope transitions; one release path,
  since line mode is the R = 1 case of the last-line rule; invariants generalized
  from line entries to region entries, with exact registration added. The owner's
  GetS returns GrantM, so region results show fewer permission misses than line
  mode; report this as an effect of coarse permission.
- **Interface:** PutS/PutM gain the last-line bit. The `req` channel
  message in `dgc_pkg.sv` and [0003](0003-line-rtl-interface.md) carries it. The
  0003 `grant` channel already has a `scope` field.
- **Region RTL:** a region-match scan in the cache for probes, grant promotion, and the
  last-line bit; GrantM accepted for GetS; region counters. New assertions:
  no probe whose scope covers the cache's outstanding line; promotion only at
  GrantM installation; the last-line bit matches the cache's contents; an entry
  is freed only when its mask is empty, and a clear bit leaves it unchanged.
- **Results:** `measurement_scope` `diagnostics_v2` replaces `line_diagnostics_v1`
  for both modes; `run_model.py`, the RTL counters, and the DPI comparison
  use the shared set. `tracking_bits` is an analytical calculation from the
  configuration; analysis scripts for it remain unimplemented.
- **Directed tests** (hand-calculated counts): same-region read sharing;
  collateral downgrade; false invalidation; upgrade promotion then a local
  write hit; the owner's miss getting GrantM; releases that are and are not the
  last line, including evicting a region's only line to make room for another
  line of the same region (the entry is freed, then reallocated as S); region
  table replacement with dirty lines; region boundaries; the existing line test
  traces replayed in region mode. Every
  [region-mode test trace](../../workloads/tests/README.md#region-mode) runs in
  the model's automated replay suite and in `make rtl-test`, whose preset matrix
  includes the region configs.
