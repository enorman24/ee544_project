# 0008 — Owner bypass in dual mode (model only)

Date: 2026-11-15. Status: **accepted** by Elliot on 2026-11-15, with the
[review answers](#review-answers) below; implemented in the model. Elliot chose
the scope and the main options ([plan](../plans/2026-11-15-owner-bypass.md),
"Decisions"); this record turns them into rules.
The rule text is in [the protocol](../protocol.md#owner-bypass),
[configuration](../configuration.md#fields), and
[metrics](../metrics.md#owner-bypass-counters); this record
gives the reasons and alternatives. The recently-split filter (plan Part 2)
and the RTL are deferred.

## Context

Every dual-mode miss goes to the directory, even when the requester owns the
region and no other agent has touched it. `owner_region_lookups`
([metrics](../metrics.md#owner-region-lookups)) counts those lookups: the
ones that find the requester's own region entry and no line entry.

HSC (Power et al., MICRO 2013, §4.1-4.3, read) gives each cluster a region
buffer of regions it holds permission for; a miss in such a region goes
straight to memory without the directory. CGCT's region array (Cantin et al.,
ISCA 2005) does the same per processor. Dual mode already records, in its
region entry, that one agent owns a region privately (MGD §3.3), so that entry
can serve as the bypass permission. MGD §7 names this direction as future work
("whether DgD's region-level information can enable other optimizations").

The cost is presence. A bypassed miss never sets its presence bit, so the
directory must treat every line of a bypass-granted region as possibly held
by the owner: splits and replacement must probe the owner whatever the bits
say.

## Decision

Rows 1-5 are Elliot's choices; the rest are rules the plan fixes.

| # | Topic | Rule | Alternatives considered |
| --- | --- | --- | --- |
| 1 | Scope | Dual mode, model only. The RTL and DPI reject a nonzero `owner_bypass_entries`. The recently-split filter is deferred | Model and RTL together: 4-5 more days before knowing whether the bypass pays |
| 2 | Grant state | Two bits per dual region entry: none, granted, revoked | One bit (granted or not): a revoked entry must still be treated as possibly holding unseen lines, so it would have to stay "granted" and be re-granted wrongly, or be swept at once |
| 3 | Sweep | Replacing a granted or revoked victim sends one REGION-scope ProbeI to the owner with an R-bit exclusion mask of the lines a line entry tracks. The owner handles it as a region-mode REGION probe, keeping masked lines. The mask counts in that probe's header bytes. None victims keep the per-present-line LINE probes | One LINE ProbeI per region line, skipping lines a line entry tracks (the plan body): R messages for a granted victim, most of them empty. A REGION probe without a mask: invalidates lines that line entries track |
| 4 | Resync | None. A lingering entry (owner holds nothing, bits empty) stays until replacement; measure `bypass_stale_probes` and add a resync only if the cost is large | A message by which the owner reports its held lines, letting the entry be freed or turned back to none |
| 5 | Link class | Bypass MemRead and MemData count on the existing memory links with cause `coherence`, as software mode's do | A new cache-to-memory link class and latency coefficient |
| 6 | Agent table | Per agent, `owner_bypass_entries` entries in `owner_bypass_ways` ways, set = region number mod sets; valid bit and region tag only; follows `replacement`; capacity victims are dropped silently | HSC's buffer is inclusive of its cache (evicting an entry evicts its lines): more traffic, no safety gain here, since a missing tag only sends misses to the directory |
| 7 | Grant | At a "Neither" allocation, grant when bypass is on and no line entry tracks any of the R lines (R line-table searches). The GrantM carries a grant bit; granted at Commit. Re-grant at the owner's next directory miss on its granted entry | Grant without the line-table check: unsafe, since line entries outlive region entries (protocol example) |
| 8 | Bypass path | Release any victim first, then check the tag; on a hit, MemRead and MemData, install M clean, complete with no directory message. Data misses only | Bypass permission misses: impossible, as dual region lines are M and S copies have line entries |
| 9 | Releases | An owner release with no line entry in a granted or revoked entry is accepted whatever its bit. Such an entry is not freed when its bits empty; an owner release it handles with the last-line bit set frees it, and the owner drops its tag | Free on empty bits, as today: lets another agent get M beside the owner's unseen dirty line (protocol example) |
| 10 | Split revocation | A split of a granted or revoked entry starts the line entry M, {owner} whatever the bit, probes with a revoke bit if granted, publishes revoked, and never frees the region entry | Probe only on a set bit, as today: reads stale memory when the target is an unseen dirty line |
| 11 | Invariants | Coverage by line entry, set bit, or the owner's granted or revoked entry; covering registration even under `notify`; only none entries must keep a set bit; a tag implies a granted entry owned by its holder; a granted region has no line entries | — |
| 12 | Counters | A `bypass` object last in `model_only_counters`: `bypassed_misses`, `bypass_grants`, `bypass_grants_refused`, `bypass_revocations` (`split`, `region_replacement`), `bypass_stale_probes`, `bypass_sweep_probes`, `bypass_unseen_releases`, `bypass_table_evictions` | New `diagnostics_v5` counters: would force an RTL change for a model-only feature |
| 13 | Storage | g = 2 bits per dual region entry in tracking_bits; the agent tables reported separately as `bypass_table_bits`, plus one equal-budget variant that charges them | Charge the agent tables always: they are cache-side state, which tracking_bits excludes for caches too |

### Standard practice or project simplification

- **Standard:** a region-permission buffer at the requester that lets misses
  skip the directory (HSC §4, read; CGCT, abstract read); inclusive
  replacement by probing the owner; coarse probes with one ProbeDone (region
  mode here, HSC's region probes).
- **New, to our knowledge:** the DgD private-region entry as the bypass
  permission (MGD §7 leaves it open), with conservative presence and splits as
  revocations.
- **Simplifications:** serialized operations, so no bypass read can race a
  revocation (HSC needs MSHRs for that race, §2.2); silent tag drops; no
  per-line bits in the agent table; no resync; the exclusion mask, which a
  real design might replace with per-line probes or by keeping lines alive.

## Consequences

- **Specs (on acceptance):** drop the proposed markers and fold the sections
  in. These accepted statements become false with bypass on and must point to
  the bypass rules:
  - [Protocol](../protocol.md): "dual mode uses only LINE" (Logical
    interfaces); a dual victim's one LINE ProbeI per present line (Capacity
    and replacement); split steps 2 and 4 and the free-on-empty release rule
    (Dual-grain mode); "a valid region entry still always has a set presence
    bit"; the dual safety-check line; "This version does not bypass directory
    requests".
  - [Metrics](../metrics.md): "all 19 effective fields" (21); dual "sends no
    REGION-scope probes" as the reason the false-invalidation counts are 0;
    "under `notify` ... `empty_probe_targets` is 0"; miss causes summing to
    `directory_demand_lookups`.
  - [Configuration](../configuration.md): the two fields join the Fields
    table after `clean_eviction`.
- **Model:** the agent tables, the bypass state, the grant and line-table
  check, the bypass path, unseen releases and the last-line bit in dual
  caches, split revocation, the masked sweep and its header bytes, the
  counters, the new invariants, and reset of the tables. Config parsing and
  the result's 21 fields.
- **RTL (deferred):** `dgc_cfg_sv` and `dgc_open` parse the two fields and
  reject a nonzero `owner_bypass_entries`; nothing else changes, so `make
  rtl-test` stays as it is. A later RTL would add the grant and revoke bits,
  the mask field, a cache memory port, and the R-step searches.
- **Configs:** every file in `configs/` gains `owner_bypass_entries: 0` and
  `owner_bypass_ways: 1` (staging needs Elliot), plus small bypass configs.
- **Scripts:** `run_model.py` and `compare_modes.py` carry the fields and the
  `bypass` object; `compare_modes.py` adds g, `bypass_table_bits`, and the
  charged variant.
- **Experiments:** hold caches, traces, seeds and options equal; run `notify`
  and `silent`; show probe messages and `empty_probe_targets` beside lookups.
  Under `tree_plru`, bypassed misses do not touch the region entry, so watch
  `region_directory_evictions` of granted entries. Under `silent`
  (workloads-v2, 16 tags in 4 ways, medians of 3 seeds) most workloads match
  `notify`. handoff gains most (net messages saved per 1,000 records +307
  against +244 at x2): a silently dropped bypassed line sends no last-line
  release, so its entry and tag are not freed and more misses bypass (56% of
  dual lookups against 49%), but more entries linger, so `bypass_stale_probes`
  (20 against 5 per 1,000) and sweeps (12 against 0) rise. llm_serve_paged
  loses more (−34 against −15). Plain dual already has empty probes under
  `silent`, so there `bypass_stale_probes`, not `empty_probe_targets`,
  measures the bypass's probe cost.
- **Off values:** with `owner_bypass_entries: 0`, every existing trace and
  config matches today's runner once the new fields and the `bypass` object
  are removed.

## Tests

Directed traces, hand-counted in [workloads/tests](../../workloads/tests/README.md)
before running (R = 4 unless stated):

1. A grant, then three bypassed misses: 1 lookup and 4 MemReads.
2. A split of an unseen dirty line on a read, with and without `forward`.
3. A split on a write to a line the owner does not hold: an empty ProbeI.
   Under `exclusive`, b's GetS of such a line gets S.
4. The owner's miss after revocation goes to the directory and sets a bit.
5. Unseen PutM and PutS; an entry with no bits survives; a last-line release
   frees it; b's misses on a lingering entry each split. Also a last-line
   victim in the target's own region, which frees the entry before the tag
   check, so the miss goes to the directory.
6. Sweeps: a granted victim (one REGION ProbeI, zero mask, unseen dirty lines
   written back); a revoked victim with a line entry (mask bit set, the owner
   keeps that line, as A0 in the dual region-replacement trace); a revoked
   victim whose owner holds only masked lines (`empty_probe_targets` +1); and
   one at R = 16 where the mask adds header bytes.
7. A grant refused over a live line entry.
8. A tag dropped for capacity, then a re-grant.
9. An Upgrade by the owner of a split line.
10. A silent eviction of a bypassed line, then a split.

Property tests replay the test traces and `random` presets with bypass on
(small E and tables; `silent`, `forward`, `exclusive`), check the invariants
and scoreboard every record, read data equal to a bypass-off run, and
lookups + `bypassed_misses` = misses in dual mode.

## Review answers

Elliot, 2026-11-15, on the spec's open questions:

- Only an owner release that no line entry tracks can free the entry with
  the last-line bit (row 9): accepted.
- The sweep is sent even when every line is masked: accepted.
- Accepted without objection: an entry in state none ignores the last-line
  bit (today's rule); the new fields follow `clean_eviction` in results;
  `bypass_revocations.region_replacement` counts only victims still granted.
- A REGION-scope ProbeI alone implies the tag drop; sweeps carry no revoke
  bit: accepted. Revisit only if dual mode ever sends REGION probes for
  another purpose (MGD's merge would not: it sends no message).
- After the implementation review: the clear-bit split count missed probes
  from a line-entry demand to a stale owner. It is widened to every
  line-scope probe sent to an owner only because of the bypass and renamed
  `bypass_stale_probes` ([metrics](../metrics.md#owner-bypass-counters)),
  which decides the resync (row 4).
