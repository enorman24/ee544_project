# 0009 — MGD-style dual variant: lazy merge and shared pool (model only)

Date: 2026-11-15. Status: **accepted, implemented** (accepted 2026-11-15,
Elliot's answers; spec-to-code permission; implemented in the model and
`scripts/compare_modes.py`). Elliot answered the five
questions of the [plan](../plans/2026-11-15-mgd-dual-variant.md)
("Decisions"); this record turns the answers into rules.
The rule text is in
[the protocol](../protocol.md#dual-variant-lazy-merge-and-shared-pool),
[configuration](../configuration.md#fields), and metrics
([counters](../metrics.md#dual-variant-counters),
[storage](../metrics.md#dual-variant-storage)); this record gives the reasons,
the alternatives, and the tests. It covers
[IMPROVEMENTS.md](../../IMPROVEMENTS.md#after-the-novelty-review) item 47
(which absorbs item 16) and the dual-split sweep of item 28.

## Context

Dual mode ([0005](0005-dual-mode-acceptance.md)) departs from MGD's dual-grain
directory (Zebchuk, Falsafi, Moshovos, MICRO 2013) in two ways that the
novelty review ([H2](../plans/2026-11-15-novelty-review/3-critic-holes.md))
blames for dual's weak results: two fixed tables that split the bits half and
half, and no merging. In the
[workloads-v2 results](../../results/README.md#workloads-v2), per 1,000
records, `read_shared` at budget x0.5 has 104 coherence-caused misses in dual
against 3.7 in line mode, and `flag_queue` at x1 already has 73
split-replacement misses. Dual's line table has 28 entries at x0.5 and 56 at
x1, where line mode has 64 and 128.

This record adds both MGD features as separate options, so one experiment can
say which departure cost what, and a fixed-split sweep as the control for the
pool.

It changes rules that 0005 accepted, each only when its option is on:

- 0005's Tables row deferred "one table with mixed entry sizes, as in MGD";
  the pool is that table. Its Merging row chose "None"; `dual_merge: lazy` is
  the alternative it listed.
- 0005's Region entry and Invariants rows say a set presence bit means the
  owner holds the line in M, with no upgrades in a region entry. Elliot's
  answer 1 widens the bit to "the owner alone, in S or M" and serves the
  owner's upgrade from the region entry.
- [0008](0008-owner-bypass.md) row 8 gives "S copies have line entries" as the
  reason permission misses never bypass. The conclusion stands; the reason
  becomes "or a set bit in an entry whose owner holds no tag".

With the off values (`none`, `0`, `1`) every 0005 and 0008 rule is unchanged.

## Decision

Rows 1-5 are Elliot's answers; the rest are rules the plan fixes.

| # | Topic | Rule | Alternatives considered |
| --- | --- | --- | --- |
| 1 | Merge S copies | Yes: a victim line entry merges whether its single sharer's copy is S or M. A set presence bit then means "the owner alone, in S or M", and the owner's later GetM or Upgrade is answered from the region entry with no probe | M only: keeps today's meaning of the bit, "an Upgrade always finds a line entry" and four counter definitions, at about half the change. But MGD's condition has no state test, and the S case is the common one after a reader leaves, so M only would under-credit the feature being tested |
| 2 | Slot size | One size: every pool slot holds a valid bit, a type bit, and the larger entry body. The padding is charged to the budget | A region entry spanning two line-sized slots: no padding on line entries (the pool holds 70% of line mode's entries at the headline sizes when everything is shared), but needs a two-slot allocation and replacement rule |
| 3 | Victims | Type-blind: the set's `replacement` state alone picks the victim. One exception: a split never evicts the region entry it splits | Preferring line victims, or mergeable ones: a region victim can cost up to R invalidations and a line victim at most A, so it might lose fewer copies, but it is a new policy to tune and not MGD's |
| 4 | Cause | By the allocation: a split's victim is `split_replacement` and a new region entry's victim is `directory_replacement`, whatever the victim's type | By the victim's type: the miss-cause rows keep their wording, but "a split's victim is `split_replacement`" (today's rule) would break |
| 5 | Fixed-split control | In the same experiment: dual mode with 25%, 50% (plain `dual`) and 75% of the bits given to the line table, from one `compare_modes.py` key, `dual_line_shares` | Skipping it: the pool makes the split moot, but its gain over the best fixed split would stay unknown |
| 6 | Fields | `dual_merge: none \| lazy`, `dual_pool_entries` (0 is off), `dual_pool_ways` (at least 2 with the pool on). Merge and pool are separate, and all four combinations run | One `dual_variant` field with three or four values: cannot grow, and hides that the two options are independent |
| 7 | Merge rule | At replacement of a line entry whose mask names one agent o, if a published region entry of its region is owned by o: set the bit, free the entry, send nothing. Published at Commit; touches no replacement state. Never scans, never creates a region entry | Eager merging when a mask shrinks to the owner: more merges, but a scan or an extra lookup on every release, and not MGD's rule |
| 8 | Split of a merged line | Unchanged: the line entry starts M, {owner} and the owner is probed; a ProbeS that finds an S copy changes nothing and returns only ProbeDone | Recording S or M per presence bit so that a read of an S copy needs no probe: R more bits per region entry for one saved probe |
| 9 | Pool lookup | A line entry in set (line number) mod S, a region entry in set (region number) mod S; a demand reads both sets and matches type and tag. The four lookup rows and line-entry precedence are unchanged | MGD's single lookup, which restricts region entries to half the ways and block entries to the other half (§3.2.1): half the associativity for each type |
| 10 | Replacement policy | `round_robin` or `tree_plru` within a set, one state per set for both types; a demand touches the region entry, then the line entry | MGD's skewed hashing with zcache-style relocation and a global timestamp (§3.2, §3.2.2): a much larger change, left out as a labeled simplification |
| 11 | Scope | Model only. `dgc_cfg_sv` and `dgc_open` reject `lazy` and a nonzero `dual_pool_entries`, naming the field | Model and RTL together: several more days before knowing whether either option pays |
| 12 | Owner bypass | Every combination is legal. A merge targets only a none or revoked entry and changes no bypass state. With the pool the grant check runs after the allocation's victim is removed, and a sweep takes the allocation's cause | Forbidding bypass with the variant: simpler tests, but the bypass experiment could not be repeated on the pool |
| 13 | Counters | A `dual_variant` object last in `model_only_counters`: `line_entry_merges`, `unmerged_single_sharer_victims`, `merged_line_upgrades`, `pool_peak_entries_live`, `region_entries_evicted_by_splits`, `line_entries_evicted_by_region_allocations` | New shared counters: would force an RTL change for a model-only feature |
| 14 | Storage | Merge adds no bits. `P * (2 + max(T'_L + 2 + A, T'_R + p(A) + R + g))`; at equal budget the pool gets whole sets within all of B, with the base line table's ways. Modes `dual_merge`, `dual_pool`, `dual_pool_merge`, and `dual_line<p>` for the control | Giving the pool B/2 as each dual table gets: would hide the pool's point, that no bits are stranded in the wrong table |

### Standard practice or project simplification

- **Standard (MGD, read for the plan):** one structure for both entry types
  with a type bit and equal-size entries (§3.1, §3.2); victims chosen without
  regard to type (§3.2.2); merging only when evicting a single-sharer block
  entry whose sharer owns the region (§3.3); inclusive replacement by
  back-invalidation (§3.2.3).
- **Simplifications:**
  - `round_robin` or `tree_plru` within a set, instead of a different hash
    per way, relocation of entries, and a global timestamp.
  - Two set reads per demand instead of MGD's single lookup.
  - No insertion queue (§3.4.2); operations are serialized, so the split's
    skip stands in for a real design's lock on an entry in use.
  - Padded slots where the two entry sizes differ. MGD's are the same size
    "for 16 to 64 cores" with 1 kB to 4 kB regions (§3.1); ours match only
    when A is near R.
- **Project choices where MGD is silent:** the meaning of a set bit after an
  S merge and the owner's upgrade through the region row (inferred from §3.4
  case 4(i), where the owner's request finds its region entry); the cause
  rule; the interaction with the owner bypass, which MGD does not have.

## Consequences

- **Specs (applied):** the sections linked above, and pointer clauses in the
  protocol (status, Upgrades without data, Capacity and replacement,
  Dual-grain mode, the bypass path), configuration (status, Fields, RTL
  subset, Fixed values) and metrics (status, Split and capacity work).
- **Specs (applied on implementation):** the "not yet implemented" markers
  are gone. These accepted statements, false with an option on, now point to
  the new rules or are reworded:
  - [Protocol](../protocol.md), with merge: "A set bit means the owner holds
    that line in M" and "no S state, no upgrades" (Dual-grain mode); "There
    is no merging"; "an Upgrade always finds a dual line entry"; "Before
    reusing a directory slot, ProbeI every registered holder" (a merge sends
    none); "an S copy always has a line entry" (bypass path).
  - Protocol, with the pool: "dual uses both" tables and the per-table set
    rules of Capacity and replacement; "A dual demand looks up both tables,
    so it touches the entry it finds in each" (the order now matters).
  - [Metrics](../metrics.md): "all 21 effective fields" (25, after 0010's
    one); the `model_only_counters` list, which ends at `bypass`; "Each table
    has one eviction cause per mode"; "Traffic from a line-table victim
    evicted to make room for a split is split_replacement ... region-table
    victims are directory_replacement"; the miss-cause rows
    `directory_replacement` and `split_replacement`; "dual mode counts 0"
    bypass-eligible lookups under `notify`; "An Upgrade always finds a line
    entry, so it never counts" (owner-region lookups); "Sweep traffic and
    invalidations have cause `directory_replacement`".
  - [Configuration](../configuration.md): the status sentence about the
    parser; the three off values join the values that reproduce the two-agent
    behavior.
- **Model:** the victim check and merge in line-entry replacement; the region
  row for the owner's GetM and Upgrade; a ProbeS that finds an S copy; the
  pool table with a type per slot, the two-set lookup, the touch order, the
  victim choice with the split's skip, causes by allocation; the counters and
  the changed invariants. Config parsing and the result's 25 fields. The
  stale-owner state behind `bypass_stale_probes` must also end when a region
  entry holding a merged bit is freed or replaced
  ([counters](../metrics.md#dual-variant-counters)).
- **RTL:** `dgc_cfg_sv` and `dgc_open` parse the three fields and reject
  `lazy` and a nonzero `dual_pool_entries`; everything a config field must
  reach is in [change these together](../README.md#change-these-together).
  Nothing else changes, so `make rtl-test` stays as it is.
- **Configs:** every file in `configs/` gains `dual_merge: none`,
  `dual_pool_entries: 0` and `dual_pool_ways: 1` after `region_entry`
  (staging needs Elliot). The directed traces set the options in the model
  tests.
- **Scripts:** `run_model.py` and `compare_modes.py` carry the fields and the
  `dual_variant` object. `compare_modes.py` adds the pool formula and budget
  rule, the three modes, the `dual_line_shares` key with its `dual_line<p>`
  modes, and the new counters in its summaries. Its `directory_tables` must
  describe the pool as one table, since `cacti_estimate.py` reads it.
- **Experiment:** one new file with the workloads, seeds and grant of
  `workloads-v2.yml`; modes `line`, `dual`, `dual_merge`, `dual_pool`,
  `dual_pool_merge`; `dual_line_shares: [25, 75]`; budgets x2, x1, x0.5 and
  x0.25, the ones where every mode fits a set
  ([sizes](../metrics.md#dual-variant-storage)). Hold caches, traces, seeds,
  grant and options equal, and report achieved bits beside every result:
  whole-set rounding leaves each variant a different amount under B.
- **Off values:** with `dual_merge: none`, `dual_pool_entries: 0` and
  `dual_pool_ways: 1`, every existing trace and config gives the result of a
  runner built just before this change, once the three fields and the
  `dual_variant` object are removed.

What the runs should answer, per workload and budget (predictions, not
results):

- *Pool:* does `dual_pool` reach line mode's coherence-caused misses where
  dual thrashes (`read_shared` x0.5, `flag_queue` x1), and is its smallest
  sufficient budget at or below dual's everywhere? H2 predicts yes; MGD §5.6
  says separate structures "would require over 50% more regions". If
  `dual_line25` or `dual_line75` does as well, the gain is the split, not the
  pooling.
- *Merge:* how many victims merge, and do `split_replacement` misses fall?
  Few merges are expected in `read_shared` and `flag_queue`, whose line
  entries have two sharers, and more where one agent keeps a region and
  another briefly touches a line. `unmerged_single_sharer_victims` bounds
  what a more aggressive merge could add.

## Tests

Directed traces, hand-counted in
[workloads/tests](../../workloads/tests/README.md) from the spec sections
before running. CPU is agent 0 and accel agent 1; G, H, K and M are regions
with lines G0-G3 and so on (R = 4). Each trace names an existing config and
the fields to change; sizes not named may be changed if a case needs it, and
the README says so.

Merge, on two tables (`dual_merge: lazy`):

1. **Merge of an S, {owner} victim** (`dual-small-l.yml`, 1 line entry, with
   `accel_cache_lines: 1` and `cache_ways: 1`; the CPU's cache is then
   direct-mapped, so pick lines that fall in different sets of it). CPU
   writes G0, G1 and H0;
   accel reads G1 (a split: G1 at S, {CPU, accel}); accel reads H0, which
   first releases G1 (PutS: G1 at S, {CPU}) and then splits H, whose victim
   is G1's entry: merged. CPU reads G1: a hit. `line_entry_merges` 1,
   `line_directory_evictions` 1, no ProbeI and no `split_replacement`
   invalidation.
2. **Merge of an M, {owner} victim held dirty** (`dual-small-l.yml`, and with
   `dirty_transfer: forward`). CPU writes G0, G1 and H0; accel reads G1; CPU
   writes G1 again (G1 at M, {CPU}); accel reads H0 (G1's entry merges);
   accel reads G1. The last read is a split of a set-bit line: its victim,
   H0's entry with two sharers, is probed at both; then the ProbeS returns
   the CPU's dirty G1 as ProbeData (under `forward`, FwdData to the accel and
   ProbeData for memory, as for any forwarded GetS), and the accel reads the
   CPU's second value.
3. **The owner's write after an S merge** (trace 1's config, and with
   `upgrade_grant: permission`). Trace 1, then CPU writes G1, then accel
   reads G1. The write is a permission miss answered by the region entry: no
   probe, the bit unchanged, `merged_line_upgrades` 1, and it adds one
   owner-region lookup and one bypass-eligible lookup; a GetM with a memory
   read under `data`, an Upgrade granted without data under `permission`. The accel's read then
   gets the written value through the split's ProbeS. With one line slot that
   split also replaces H0's entry, S, {CPU}, whose region entry trace 1's
   split freed: it is probed (`unmerged_single_sharer_victims` 1).
4. **No merge** (`dual-small-l.yml`). Three victims, each probed: a line
   entry with two sharers; a single sharer that is not the region's owner
   (`unmerged_single_sharer_victims` +1); and a single sharer whose region
   entry was freed earlier, for example by the split that cleared its last
   bit (`unmerged_single_sharer_victims` +1). `line_entry_merges` stays 0.
5. **A victim in the split's own region** (`dual-small-l.yml`). CPU writes G0
   and G1; accel reads G1; CPU writes G1 (G1 at M, {CPU}; G has only G0
   present); accel reads G0. That split's victim is G1's entry, which merges
   into G while G0's bit is cleared, so G's entry stays with only G1
   present. Then CPU reads G2: the "Region entry owned by a" row, not
   "Neither".
6. **After a merge** (trace 5's start; `cpu_cache_lines: 2` and
   `cache_ways: 2` for the first case, so the owner's cache replaces the
   merged line, which also makes the accel cache 2-way;
   `directory_region_entries: 1` and `directory_region_ways: 1` for the
   second). The owner replaces the merged line in its cache: the release is
   handled by the region entry and clears the bit. In a second trace, a "Neither" allocation replaces the
   region entry: one ProbeI per set bit, the merged line included.
7. **Merge under `silent` of a copy its owner dropped** (`dual-silent.yml`, 2
   cache slots, with `directory_line_entries: 1` and
   `directory_line_ways: 1`). Under `silent` no PutS ever shrinks a mask, so
   the single sharer must become the owner afterwards: CPU writes G0; accel
   reads G1 (a split of a clear-bit line: G1 at S, {accel}); the CPU replaces
   G0 (PutM, which frees G's entry); accel reads G2 ("Neither": the accel now
   owns G); the accel drops G1 silently; CPU reads G2 (a split whose victim,
   G1's entry, merges: a stale set bit); CPU reads G1 (a split of a set-bit
   line whose victim, G2's entry with two sharers, is probed; the ProbeS to
   the accel finds nothing, `empty_probe_targets` 1).
8. **Merge into a revoked bypass entry** (`dual-small-l.yml` with
   `owner_bypass_entries: 4`, `owner_bypass_ways: 4`,
   `directory_region_entries: 1`, `directory_region_ways: 1`). CPU reads G0
   (granted) and writes G1 (bypassed); accel reads G1 (the split revokes G);
   CPU writes G1 (G1 at M, {CPU}); accel reads G0 (a split whose victim, G1's
   entry, merges into the revoked entry); CPU reads G2 (a directory miss on
   its revoked entry: no grant bit); accel reads K0 ("Neither": G is swept
   with G0 masked; the sweep writes back the merged, dirty G1 and invalidates
   it and the clean G2).

Pool (`dual-default.yml` with the pool fields; `round_robin` unless stated):

9. **One type only** (`dual_pool_entries: 8`, `dual_pool_ways: 8`). (a) The
   CPU reads one line in each of eight regions: eight region slots, no
   eviction. (b) The CPU writes two lines in each of three regions and the
   accel reads all six: every region entry is freed by its second split and
   the pool ends with six line slots, no eviction. `pool_peak_entries_live`
   is the peak of the sum of both types, counted after each Commit, when
   entries are published: a split's new line entry and the region entry its
   Commit frees count once (6 in (b), not 7).
10. **The split's skip** (`dual_pool_entries: 4`, `dual_pool_ways: 4`; then
    with `replacement: tree_plru`). Every way valid, the `round_robin`
    pointer at the way of the region entry being split: the victim is the
    next way and the pointer ends two ways on. Under `tree_plru` the same
    trace never picks the split region's way.
11. **Cross-type victims** (4-slot pool). A split that evicts another
    region's entry: per-present-line ProbeIs with cause `split_replacement`,
    `region_entries_evicted_by_splits` 1, and the owner's next miss on such a
    line has data cause `split_replacement`. A "Neither" allocation that
    evicts a line entry: cause `directory_replacement`,
    `line_entries_evicted_by_region_allocations` 1, and the holder's next
    miss has data cause `directory_replacement`.
12. **Sets** (`dual_pool_entries: 8`, `dual_pool_ways: 2`: four sets). The
    four line entries of one region land in four different sets. The line
    entry of line 0x1000 and the region entry of region 0x4000 share set 0
    with equal stored tags, and each demand finds only its own. With
    `tree_plru`, a demand on line 0x4140 that finds both its line entry and
    region 0x4100's entry in set 1 touches the region entry first, so the
    set's next allocation replaces the region entry.
13. **Pool and merge** (4-slot pool, `dual_merge: lazy`). A "Neither"
    allocation whose line victim merges into another region's published
    entry: no probe, `line_entry_merges` 1 and
    `line_entries_evicted_by_region_allocations` 1. And a "Neither"
    allocation for G whose victim is a line entry of G with the requester as
    its only sharer: probed, not merged, because G's entry is not yet
    published (`unmerged_single_sharer_victims` 1).
14. **Pool and bypass** (4-slot pool, `owner_bypass_entries: 4`,
    `owner_bypass_ways: 4`). A split evicts another region's granted entry:
    one sweep ProbeI with cause `split_replacement`, `bypass_sweep_probes` 1,
    `bypass_revocations.region_replacement` 1,
    `region_entries_evicted_by_splits` 1. The split also revokes its own
    granted entry and probes an owner that holds nothing
    (`bypass_stale_probes` 1). A later "Neither" allocation then sweeps
    another granted entry with cause `directory_replacement`, so the trace
    ends with `bypass_sweep_probes` 2 and `bypass_revocations.region_replacement`
    2, and only the split's sweep has cause `split_replacement`.
15. **Pool and bypass: the grant check runs after the victim is removed**
    (as 14). A "Neither" allocation for G evicts the only line entry of G and
    is granted; with a second line entry of G left in the pool it is refused
    (`bypass_grants_refused` 1). Those line entries come from splits of
    granted G, which revoke it and count `bypass_stale_probes`.
Merge again, added with the traces and the implementation:

16. **A ProbeS that finds a merged S copy** (trace 1's config). Trace 1, then
    the accel reads G1: a split of the merged bit whose ProbeS finds the CPU's
    S copy and changes nothing: no ProbeData, no downgrade, not an empty
    target (rule 8). Its victim, H0's entry, S, {CPU}, is probed
    (`unmerged_single_sharer_victims` 1).
17. **The stale-owner mark through a merge** (`dual-small-l.yml` with
    `accel_cache_lines: 1`, `cache_ways: 1`, `dual_merge: lazy`,
    `owner_bypass_entries: 4`, `owner_bypass_ways: 4`; records written in the
    model test, not a trace file). The CPU gets G and H granted; the accel's
    read of G1 splits G with the bit clear and the CPU holding nothing
    (`bypass_stale_probes` 1); the accel's read of H0 releases G1 (S, {CPU})
    and splits H, whose victim, G1's entry, merges into revoked G. Then either
    the accel reads G1 again, a split of the merged bit whose probe counts
    once (`bypass_stale_probes` 2: the mark continued through the merge); or
    the CPU's read of K0 replaces G0, whose last-line release frees G, the
    CPU's read of G2 re-grants G, and the accel's read of G1 splits it with
    the bit clear: `bypass_stale_probes` 2, not 3 (the mark ended with G). With
    two region slots, the accel's read of M0 instead sweeps revoked G (a
    replacement), and after G is re-granted the same split again gives 2, not 3.

Tests 1-16 are 21 traces in workloads/tests; tests 6, 9, 12, 13 and 15 have
two each.

Script tests for `compare_modes.py`: the pool sizes and the 25% and 75% table
sizes in [metrics](../metrics.md#dual-variant-storage); `dual_line50` selects
exactly `dual`'s tables; a budget that leaves no set stops the experiment.

Property tests replay the test traces and the `random` presets for each of
`dual_merge`, pool, and both (small tables; `silent`, `forward`, `exclusive`,
`permission`; bypass on and off) and check:

- the invariants and the byte scoreboard after every record, and read data
  equal to the run with the options off;
- **pool against two tables:** when neither run replaces a directory entry
  (fully associative, with a slot for every unit touched), caches and every
  counter outside `dual_variant` are equal;
- **merge on against merge off:** in any run where no line entry is
  replaced, everything is equal;
- the off-value check above.

## Details the plan left open

Filled here from the answers and the accepted rules; none departs from an
answer.

- A ProbeS that finds an S copy (new with merge) changes nothing, sends no
  data, and is not an empty probe target.
- An Upgrade that finds no line entry and anything but its own region entry
  with the bit set is an error.
- The exact `round_robin` skip: the next way, and the pointer advances past
  the way taken.
- With the pool and the bypass, the grant's line-entry check runs after the
  allocation's victim is removed (the model's order today).
- `line_entries_evicted_by_region_allocations` counts merged victims too, as
  `line_directory_evictions` does.
- The stale-owner state behind `bypass_stale_probes` continues through a
  merge, and ends when the region entry holding the merged bit is freed or
  replaced.
- The control's key and mode names (`dual_line_shares`, `dual_line<p>`), its
  floor rule, and that 50% is plain `dual`.
- The four new fields of 0010 and this record are ordered `region_entry`,
  `dual_merge`, `dual_pool_entries`, `dual_pool_ways`, before `seed`.
- Trace 7 needs an ownership change: under `silent`, no other path was found
  by which a line entry comes to name only an owner that dropped its copy
  (reasoning from the rules, not a run).

## Open question

**Run the variant at other sizes too?** The plan's size table includes the
headline sizes, but the answers name no experiment beyond "the same
experiment" as the control.

- *Recommendation:* `workloads-v2` first, as specified above; then
  `agents4-tiny` at x2 to x0.5 (the budgets where the 25% and 75% shares fit)
  and the headline sizes together with [0010](0010-sectored-region.md)'s
  headline run.
- *Why:* the motivating numbers are from `workloads-v2`, and the padding
  matters only at the headline sizes (a 33-bit slot against a 23-bit line
  entry), which the small runs cannot show.
- *Case for the other:* `workloads-v2` alone answers H2's question for the
  report, and each further size is another set of runs to explain.

Check your understanding: G's region entry is revoked, and G1's line entry is
M, {a} with a holding G1 dirty. The entry is replaced and merges. Which later
events can still get G1's bytes to memory, and why is none of them needed at
the merge itself?
