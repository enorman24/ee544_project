# MGD-Style Dual Variant Plan: Lazy Merge and Shared Pool

Status: draft for Elliot's review. Nothing here is accepted as specification
or implemented. Model only.
Elliot answered the open questions on 2026-11-15 ("Decisions" below); the
rules are now in [0009](../decisions/0009-mgd-dual-variant.md).
Covers [IMPROVEMENTS.md](../../IMPROVEMENTS.md#after-the-novelty-review) item
47, which absorbs item 16. It would change the
[protocol](../protocol.md#dual-grain-mode),
[configuration](../configuration.md) and [metrics](../metrics.md), and it
reverses the Tables and Merging rows of
[0005](../decisions/0005-dual-mode-acceptance.md).

Source labels: **[read]** is MGD's text (Zebchuk, Falsafi, Moshovos, *Multi-Grain
Coherence Directories*, MICRO 2013), read for this plan from the copy the
[novelty review](2026-11-15-novelty-review/1-synthesis.md) saved;
**[inferred]** is my reading of what that text implies; **[recalled]** is from
memory.

## Goal

Today's dual mode departs from MGD's dual-grain directory in two ways that the
review ([H2](2026-11-15-novelty-review/3-critic-holes.md)) blames for dual's
weak results: two fixed tables split half and half by bits, and no merging.
This plan adds both MGD features as options, so one run can tell which
departure cost what:

- **Part 1, lazy merge.** When a line entry is evicted and its only sharer
  owns the region, fold the line back into the region entry instead of
  invalidating the copy (MGD §3.3 [read]).
- **Part 2, shared pool.** One table whose slots each hold a line entry or a
  region entry, in any mix (MGD §3.2 [read]).

Off values reproduce today's dual mode exactly. Replacement stays
`round_robin` or `tree_plru`. MGD instead hashes each way differently and, as
in a zcache, moves existing entries between their alternative slots to find a
free one before evicting (§3.2.2 [read]); leaving that out is a labeled
simplification. Examples use R = 4, region G = lines G0-G3, owner a, another
agent b.

The numbers that motivate it ([results](../../results/README.md#workloads-v2),
per 1,000 records): at budget x0.5 `read_shared` has 104 coherence-caused
misses in dual against 3.7 in line mode, and at x1 `flag_queue` already has 73
split-replacement misses in dual. Dual's line table has 28 entries at x0.5 and
56 at x1, where line mode has 64 and 128.

## Part 1: lazy merge

### Rule

Whenever replacement picks a valid line entry as its victim, for line X of
region G, the directory first checks two things:

1. the victim's mask names exactly one agent, o; and
2. a region entry for G exists and its owner is o.

If both hold it **merges**: set X's presence bit in G's entry and free the
line entry. It sends no probe and no other message, and o's cache does not
change. Otherwise it probes every registered holder with ProbeI, as today.
The merge is published at Commit with the rest of the transaction, and touches
no replacement state (a presence change never does).

"Lazy" means the directory merges only when it must evict anyway. It never
scans for mergeable entries, and it never creates a region entry to merge
into; a region entry the same transaction is allocating does not count. The
check is one region lookup during replacement, the cost 0005 gave for leaving
the merge out. With two tables, line entries are replaced only to make room
for a split; with the pool, any allocation can replace one.

If the victim is a line of the region being split, its bit is set in the same
Commit that clears the target's bit. Split step 4 (free the region entry when
no bit remains) sees the merged bit and keeps the entry.

### Why it is correct

A line entry with mask {o} already says "only o may hold X". The merge moves
that same fact into G's region entry, which says "o owns G, and X is present".
Nobody else can hold X, because the mask covered every copy. If o holds X
dirty, a later split still finds it: the bit is set, so the split starts the
line entry as M, {o} and probes o
([split](../protocol.md#dual-grain-mode) step 2).

The line stays tracked by exactly one of a line entry or a presence bit: the
bit was clear while the line entry existed, and the entry is freed as the bit
is set.

### Example

Start: a owns G with G0 and G2 present. b read G1 earlier (a split, leaving G1
at S, {a, b}), then replaced its copy (PutS), so G1's line entry is S, {a}.
The line table is full. b now reads a line of another region a owns, which
needs a line entry, and replacement picks G1's entry.

- **Today:** ProbeI(G1) to a, which invalidates its copy and sends ProbeDone.
  a's next read of G1 is a `split_replacement` miss: GetS, MemRead, MemData,
  GrantM, Commit, CommitAck.
- **With merge:** the directory finds G's entry, owner a, sets G1's bit, and
  frees the line entry. No message. a's next read of G1 hits.

No merge happens for S, {a, b} (two sharers), for M, {b} when a owns G (the
sharer is not the owner), or when G has no region entry.

### When the owner's copy is S

Today a set presence bit means the owner holds the line in M. The example
above merges an S copy, so that meaning has to change or the merge has to be
refused. Recommended (open question 1): merge both, and let a set bit mean
**the owner alone may hold the line, in S or M**.

Rules that follow:

- **Owner's write to a merged S line.** A permission miss. Its GetM
  (`upgrade_grant: data`) or Upgrade (`permission`) finds no line entry and
  its own region entry with the bit set. The directory sends GrantM (with the
  line read from memory, or without data for an Upgrade), probes nobody, and
  changes no state. Memory is current because an S copy is clean.
- **Split of a set-bit line.** Unchanged: the line entry starts M, {owner}.
  If the owner's copy is S, a ProbeS downgrades nothing and returns only
  ProbeDone. That is one probe a line directory would not send (S, {a} plus a
  reader needs none), and the same cost as any split of a present line.
- **Releases and region replacement.** Unchanged: the owner's PutS or PutM
  clears the bit, and a victim region entry sends one ProbeI per set bit.

MGD's block entry holds a sharing vector and no state (§3.1 [read]) and its
merge condition is "a block entry with a single sharer" whose sharer "owns the
region" (§3.3 [read]), with no test of state. What state the owner's copy is
in afterwards, and how its later upgrade is served, the paper does not say; the
rule above is [inferred] from §3.4 case 4(i), where the owner's request finds
its region entry.

### Owner bypass (0008): compatible

Every combination of merge, pool and the
[owner bypass](../protocol.md#owner-bypass) is legal. Checked against the
bypass invariants:

| Bypass invariant | With a merge |
| --- | --- |
| Every copy is covered by a line entry, a set bit, or the owner's granted or revoked entry | The merged copy moves from a line entry to a set bit |
| A granted region has no line entries | So the victim's region is never granted: a merge only targets a none or revoked entry, and the owner holds no tag for it |
| A tag implies a granted entry | A merge changes no tag and no bypass state; a revoked entry stays revoked |
| Only a none entry must keep a set bit | A merge only sets bits |
| Registration is covering | Unchanged |

Two sentences of the bypass section need rewording, not new rules:

- "Permission misses never bypass: dual region lines are M, so an S copy
  always has a line entry." With merge an S copy can sit under a set bit, but
  only in a none or revoked entry, whose owner has no tag. The bypass path
  already serves only a miss whose target is I.
- A merge into a revoked entry sets the bit although a revoked entry is safe
  without it, so that the [sweep](../protocol.md#region-replacement-sweep)
  mask and the release rule need no special case: the merged line is no longer
  masked, so the sweep invalidates it.

Merges free line entries sooner, so a later "Neither" allocation passes the
grant's no-line-entry check more often. That is the only effect on grants.

## Part 2: shared pool

### State

One table of P slots replaces the line table and the dual region table. A slot
holds a valid bit, a type bit (line or region), and one entry of that type in
the format it has today. Every slot is as wide as the larger entry, so any
slot can hold either type (MGD §3.1 [read]: "both entry types have the same
size", with a first bit that "indicates whether it is a block or region
entry").

### Lookup

The pool has S = P / W sets of W ways. A line entry goes in set (line number)
mod S and a region entry in set (region number) mod S, the same rule as
today's two tables with one set count. A demand reads two sets, the target
line's and its region's, and matches type and tag in each. The four rows of
the [dual lookup table](../protocol.md#dual-grain-mode) and line-entry
precedence are unchanged.

Consecutive lines of a region fall in consecutive sets, so a region's line
entries spread out instead of competing for one set. Two entries of different
types with equal stored tags can share a set; the type bit tells them apart.

### Replacement

- **Which entry is evicted.** The set's `replacement` state picks the victim
  among all W ways, whatever their types (MGD §3.2.2 [read]: "Block and
  region entries are selected with equal preference"). A line victim is
  probed or merged; a region victim gets today's per-present-line ProbeIs, or
  the bypass sweep.
- **One exception.** A split never evicts the region entry it is splitting.
  Suppose a 4-slot, one-set pool holds G's region entry (owner a, G0 and G1
  present) and three line entries, and the round-robin pointer is at G's
  slot. b reads G1. Evicting G to make room would send replacement ProbeIs
  for G0 and for G1, the demand's own target, and replacement probes assume
  their scope never covers the target
  ([forwarding](../protocol.md#direct-forwarding)). So the pointer skips that
  way and takes the next. Under `tree_plru` no skip is needed: the lookup
  touched G's entry, so the tree already points away from it. The pool
  therefore needs at least 2 ways.
- **Touch order.** A demand that finds a region entry and a line entry in one
  set touches the region entry first, then the line entry, so the entry that
  served the request is the more recent. A split touches the region entry,
  then chooses the victim, then touches the new line entry.
- **Cause.** A victim's traffic and invalidations take the cause of the
  allocation that needed the slot: `split_replacement` for a split's line
  entry, `directory_replacement` for a "Neither" row's region entry. Either
  can now evict either type.

With merge on, a region allocation's line victim can merge too.

### Message sequence: a split in a pool

The 4-slot pool above, pointer at G's slot; the next slot holds line entry X
at S, {a, b}.

1. b sends GetS(G1). The directory finds no line entry and G's region entry,
   owner a: a split.
2. Victim choice skips G's slot and takes X's. X has two sharers, so it could
   not merge even with merge on: ProbeI(X) to a and to b, a ProbeDone from
   each, cause `split_replacement`.
3. G1's line entry starts M, {a} in that slot. ProbeS(G1) to a; a writes G1
   back if dirty and keeps S; ProbeDone.
4. MemRead, MemData, GrantS; b sends Commit. The directory publishes G1 at
   S, {a, b} and G with only G0 present, and sends CommitAck.

### Owner bypass

The bypass rules carry over: the grant's check is still R searches for line
entries, one per set. Two effects to watch:

- A split can now evict another region's granted entry, so a sweep can have
  cause `split_replacement`; today every sweep is `directory_replacement`.
- Under `tree_plru` a granted region whose owner bypasses looks idle. In a
  pool it competes with line entries as well as region entries, so it may be
  swept sooner. `bypass_revocations.region_replacement` shows it.

## Invariants

Changed with `dual_merge: lazy`:

- A set presence bit means the owner alone may hold the line, in S or M (was:
  in M). Under `notify` it holds it.
- An Upgrade may find no line entry: then it finds the requester's own region
  entry with the target's bit set. Today "an Upgrade always finds a dual line
  entry" ([upgrades](../protocol.md#upgrades-without-data)).

Changed with the pool on:

- A line is tracked by at most one line-type slot or one set presence bit;
  a region has at most one region-type slot.

Unchanged: one dirty holder, M excludes other copies, every copy covered,
a none region entry keeps a set bit, and the bypass invariants.

## Configuration, storage and counters

Three dual-mode fields, inactive but validated elsewhere. Merge and pool are
separate so each effect can be measured alone; all four combinations run.

| Field | Allowed values |
| --- | --- |
| dual_merge | `none` (off) or `lazy` |
| dual_pool_entries | 0 (off: two tables, as today), or a positive multiple of `dual_pool_ways`: the pool's P slots |
| dual_pool_ways | Positive; at least 2 when the pool is on; a power of two under `tree_plru` |

With the pool on, the four `directory_line_*` and `directory_region_*` fields
are inactive in dual mode. Every file in `configs/` gains three off-value
lines (`none`, `0`, `1`; staging needs Elliot), results gain three
configuration fields, and `dgc_cfg_sv` and `dgc_open` reject `lazy` and a
nonzero `dual_pool_entries`.

**Storage.** Merge adds no bits. A pool slot is a valid bit, a type bit, and
the larger entry body; both tags lose the pool's set-index bits. With g the
bypass-state bits (0 or 2):

```text
dual, pool: P * (2 + max(T'_L + 2 + A, T'_R + p(A) + R + g))
```

The padding is the price of mixing sizes. MGD's two entries are the same size
"for 16 to 64 cores" with 1 kB to 4 kB regions (§3.1 [read]; Figure 5's
widths, a 25-bit block tag with 16 sharers and a 21-bit region tag with a
4-bit owner and 16 present bits, come from a garbled text extraction). Ours
match only when A is near R:

| Sizes (one set) | Line entry | Dual region entry | Pool slot |
| --- | --- | --- | --- |
| A = 2, R = 4 (`default.yml`) | 31 | 30 | 32 |
| A = 5, R = 16 (headline) | 34 | 42 | 43 |

**At equal budget** the pool gets the largest whole number of sets within the
whole budget B, with the base line table's ways; there is no half. Computed
with the [budget rule](../metrics.md#storage-budgets), not run:

| Budget | Line mode L | Dual today, L + E | Pool P |
| --- | --- | --- | --- |
| `workloads-v2` x1 (3,328 bits) | 128 | 56 + 64 | 116 |
| `workloads-v2` x0.5 (1,728 bits) | 64 | 28 + 32 | 56 |
| Headline x1 (753,664 bits) | 32,768 | 15,072 + 11,408 | 22,832 |

So when every line is shared the pool holds about 90% of line mode's entries
at the small sizes but only 70% at the headline sizes, where 8 padding bits
ride on every line entry (open question 2). `compare_modes.py` would run
`dual_merge`, `dual_pool` and `dual_pool_merge` beside `dual`, as it runs
`dual_bypass`.

**Counters** go in a `dual_variant` object under `model_only_counters`, after
`bypass`. Each is 0 when its feature is off, and none enters the RTL
comparison.

| Counter | Counted at |
| --- | --- |
| line_entry_merges | Each line-entry victim merged instead of probed, at Commit |
| unmerged_single_sharer_victims | Each line-entry victim with one sharer that was probed because no region entry of that sharer covers it |
| merged_line_upgrades | Each GetM or Upgrade the owner's region row answers for a line it holds in S |
| pool_peak_entries_live | Maximum valid pool slots of both types together |
| region_entries_evicted_by_splits / line_entries_evicted_by_region_allocations | The two victim-and-cause pairs that two tables cannot produce |

Existing counters that change meaning:

- `line_directory_evictions` and `region_directory_evictions` count victims
  by entry type, not by table, and no longer give the cause
  ([metrics](../metrics.md#split-and-capacity-work) says they do). A merged
  victim counts as a line eviction, so evictions no longer imply probes.
- `peak_line_entries_live` and `peak_region_entries_live` count by type; with
  the pool each can reach P.
- Miss causes `split_replacement` ("replacing a dual line entry") and
  `directory_replacement` ("a dual region entry") need rewording: with the
  pool each names the allocation, not the victim's type.
- `split_owner_transfers` still counts splits that found a set bit, but the
  owner's copy may be S, so the probe may downgrade nothing.
- `permission_only_grants` can come from the region row.
- `owner_region_lookups` gains the owner's GetM and Upgrade on merged S lines
  (today "An Upgrade always finds a line entry, so it never counts").
- `bypass_eligible_lookups` is no longer 0 for dual under `notify`: such a
  GetM or Upgrade finds the bit set, probes nobody, and changes no state.

**Held equal:** caches, traces, seeds, grant, options and the budget B. Report
achieved bits beside every result: whole-set rounding leaves each variant a
different amount under B (today's dual holds 0.77 of line mode's bits at
x0.125 in `workloads-v2`; the pool would hold 0.80).

## Tests and success criteria

**Directed traces**, hand-counted in
[workloads/tests](../../workloads/tests/README.md) before running:

1. Merge of an S, {owner} victim (the example): no probe, the owner's read
   hits.
2. Merge of an M, {owner} victim held dirty, then b's read: the split's ProbeS
   returns the data; with and without `forward`.
3. The owner's write after an S merge, under `data` and under `permission`: no
   probe, the bit unchanged.
4. No merge: two sharers; a single sharer that is not the owner; a freed
   region entry. Each gets ProbeI as today.
5. A victim in the split's own region: the merged bit keeps the region entry
   when the split clears its last other bit.
6. After a merge: the owner's release clears the bit; region replacement
   probes the merged line.
7. Merge under `silent` of a copy the owner already dropped, then a split: an
   empty probe.
8. Merge into a revoked bypass entry, then its sweep invalidates the merged
   line; the entry is not re-granted.
9. Pool with only private regions (P regions fit) and with only shared lines
   (P line entries fit, where today's line table would evict).
10. A split whose round-robin victim would be its own region entry: skipped.
11. A split that evicts another region's entry, and a region allocation that
    evicts a line entry: causes and the two cross counters.
12. Sets: a region's line entries in consecutive sets; a line and a region
    entry with equal stored tags in one set; `tree_plru` touch order.
13. Pool and merge together: a region allocation's line victim merges.
14. Pool and bypass: a split evicts a granted entry (a sweep with cause
    `split_replacement`).

**Off values:** every existing trace and config matches today's runner once
the new fields and the `dual_variant` object are removed.

**Property tests**, replaying the test traces and `random` presets (small
tables; `silent`, `forward`, `exclusive`, `permission`, bypass on):

- invariants and the byte scoreboard every record, and read data equal to the
  off run;
- a run in which neither the pool nor the two tables evict (fully
  associative, with a slot for every unit touched) gives the same shared
  counters in both;
- merge on equals merge off in any run where no line entry is evicted.

**Success.** Elliot chose to build both, so there is no gate. What the runs
should answer, per workload and budget:

- *Pool:* does `dual_pool` reach line mode's coherence-caused misses at the
  budgets where dual thrashes (`read_shared` x0.5, `flag_queue` x1)? Is its
  smallest sufficient budget at or below dual's everywhere? H2 predicts yes
  for both; MGD §5.6 [read] says separate structures "would require over 50%
  more regions".
- *Merge:* how many victims merge, and do `split_replacement` misses fall? My
  expectation is few merges in `read_shared` and `flag_queue`, whose line
  entries have two sharers, and more where one agent keeps a region and
  another briefly touches a line. `unmerged_single_sharer_victims` bounds
  what a more aggressive merge could add.

## Effort and order

1. **Specs and a decision record** (0.5 day), accepted by Elliot before code.
   Wait for the owner-bypass agent to finish: this edits the same sections.
2. **Merge** (0.5-1 day): the victim check in line-entry replacement, the
   region row for the owner's GetM and Upgrade, the invariant and counter
   changes; tests 1-8.
3. **Pool** (1.5-2 days): one table with a type per slot, the two-set lookup,
   victim choice with the skip, causes; tests 9-14.
4. **`compare_modes.py`** (0.5 day): the pool formula and budget, the three
   modes, the new columns.

Merge first: it is smaller, works with today's two tables, and its tests
carry over to the pool.

## Decisions (Elliot, 2026-11-15)

- **1. Merge S copies:** yes, both S and M owner copies merge; a presence bit
  then means "owner alone, S or M".
- **2. One slot size:** yes, uniform slots sized for the larger entry, the
  padding charged to the budget.
- **3. Type-blind victims:** yes, plus the split's skip.
- **4. Cause:** by the allocation.
- **5. Fixed-split control:** yes, 25/50/75% of the bits to the line table,
  in the same experiment.
- **Spec to code:** Elliot allows implementation to start from a spec
  written strictly from these answers, unless the spec agent or the review
  finds a correctness problem or a needed departure.

## Open questions for Elliot

1. **Merge an S copy, or only M?**
   - *Recommendation:* merge both; a set bit means "the owner alone, in S or
     M".
   - *Why:* MGD's condition has no state test, so an M-only merge would
     under-credit the feature this variant exists to test. The S case is the
     common one after a reader leaves.
   - *Case for M only:* today's meaning of the bit, "an Upgrade always finds
     a line entry", and four counter definitions stay as they are, and the
     change is about half the size. S, {owner} victims would be probed as
     today; a counter of them would say what was lost.
2. **One slot size for both entry types?**
   - *Recommendation:* yes, every slot as wide as the larger entry plus a
     type bit, and charge the padding.
   - *Why:* it is MGD's organization, the formula is one line, and the
     padding is a real cost of pooling that the report should show.
   - *Case for the other:* at the headline sizes the pool holds 70% of line
     mode's entries when everything is shared. A region entry spanning two
     line-sized slots would remove the padding on line entries, at the cost
     of a two-slot allocation and replacement rule.
3. **Type-blind victims?**
   - *Recommendation:* yes, the set's `replacement` state alone, plus the
     split's skip.
   - *Why:* MGD's rule [read], and no new policy to tune.
   - *Case for the other:* a region victim can cost up to R invalidations and
     a line victim at most A; preferring line victims, or mergeable ones,
     might lose fewer copies. It would be a new policy, not MGD's.
4. **Cause by the allocation or by the victim's type?**
   - *Recommendation:* by the allocation (a split's victim is
     `split_replacement`).
   - *Why:* it matches today's rule that a split's line-table victim is
     `split_replacement` "even though it uses the ordinary eviction
     mechanism"; the per-type eviction counters still say what was evicted.
   - *Case for the other:* the miss-cause rows keep their current wording,
     and "a region entry was lost" stays one number.
5. **Also run a fixed-split sweep (item 28) as a control?**
   - *Recommendation:* yes, 25/50/75% of the bits to the line table, in the
     same experiment.
   - *Why:* the review asked whether a well-chosen fixed split already
     recovers line mode's results; without it the pool's gain over the best
     split is unknown. It needs one `compare_modes.py` parameter.
   - *Case for skipping:* the pool makes the split moot, and no workload
     knows its best split in advance.

## Standard or new

- **Standard (MGD, [read]):** one structure for both entry types with a type
  bit and equal-size entries (§3.1, §3.2); victims chosen without regard to
  type (§3.2.2); merging only when evicting a single-sharer block entry whose
  sharer owns the region (§3.3); inclusive replacement by back-invalidation
  (§3.2.3).
- **Project simplifications:**
  - `round_robin` or `tree_plru` within a set, instead of a different hash
    per way (skewed associativity), zcache-style relocation of entries, and
    a global timestamp to pick the victim (§3.2, §3.2.2 [read]).
  - Two set reads per demand instead of MGD's single lookup, which restricts
    a region's region entry to half the ways and its block entries to the
    other half (§3.2.1 [read]).
  - No insertion queue (§3.4.2 [read]); operations are serialized, so the
    split's skip stands in for a real design's lock on an entry in use.
  - Padded slots where our two entry sizes differ.
- **Project choices where MGD is silent:** the meaning of a set bit after an
  S merge and the owner's upgrade through the region row [inferred]; the
  cause rule; the interaction with the owner bypass, which MGD does not have.

Check your understanding: G's region entry is revoked, and G1's line entry is
M, {a} with a holding G1 dirty. The entry is evicted and merges. Which later
events can still get G1's bytes to memory, and why is none of them needed at
the merge itself?
