# Sectored Region Entries Plan

Status: draft for Elliot's review. Nothing here is accepted as specification
or implemented. Model only.
Elliot answered the open questions on 2026-11-15 ("Decisions" below); the
rules are now in [0010](../decisions/0010-sectored-region.md).
Covers [IMPROVEMENTS.md](../../IMPROVEMENTS.md#after-the-novelty-review) item
42, from the [filters report](2026-11-15-novelty-review/7-filters-and-other-ideas.md).
It would change the [protocol](../protocol.md#demand-transitions),
[configuration](../configuration.md) and [metrics](../metrics.md). It adds
an option beside the Region entry row of
[0004](../decisions/0004-region-mode-acceptance.md), which kept per-line bits
out of the entry so that region mode stayed purely coarse; coarse remains the
off value.

Source labels: **[read]** means I read that passage for this plan, in the
copies the [novelty review](2026-11-15-novelty-review/1-synthesis.md) saved;
**[recalled]** is from memory and unchecked.

## Goal

A region-mode variant whose entry keeps one tag for the region but a sharer
set and an M bit for each line. "Sectored" comes from sector caches, which
keep one tag for a group of lines and separate state for each
([recalled]). Sharing one line then no longer touches the region's other
lines, so region mode's false invalidations and collateral downgrades go.

It is the equal-bit control for dual mode. Dual saves storage in two ways at
once: one tag covers a region, and a private region needs only an owner and
presence bits. A sectored entry has the first and not the second, so comparing
the two at equal bits says which one dual's results come from.

The numbers that motivate it ([results](../../results/README.md#workloads-v2)):
region mode's false-invalidation data misses are 36 to 135 per 1,000 records
in four two-agent workloads at budget x2, and 74 to 93 in three of five
four-agent ones. Examples use R = 4, region G = lines G0-G3, agents a and b.

## What it is

Per line, the rules are line mode's, unchanged. What stays from region mode is
the table: one tag, one entry, and one replacement victim per region. So this
*is* a line directory with shared (sectored) tags; the plan does not claim a
protocol difference where there is none. The real differences from line mode
are two:

- **Storage.** A line costs A + 1 bits in an entry that already exists,
  instead of a whole line entry with its own tag. An entry costs R * (A + 1)
  bits however few of its lines are in use.
- **Replacement unit.** One victim drops the tracking of up to R lines, so one
  eviction can invalidate R lines at each of their holders.

A check that follows: in a run with no directory evictions, sectored mode must
match line mode on every cache state, every byte read, and every shared
counter except the per-table peaks and evictions. Any rule below that would
break this is a mistake.

## State

A sectored region entry holds a valid bit, the region tag, and for each of
the R lines an A-bit sharer mask and one M bit:

| Line's bits | Line's state |
| --- | --- |
| Mask empty | U: no registered permission |
| M bit clear, mask not empty | S, with the mask as sharers |
| M bit set, exactly one mask bit | M, that agent the owner |

The entry has no region-level state or mask; nothing reads one once grants and
probes are per line. An entry whose masks are all empty is freed, so a valid
entry always tracks at least one line. Cache state is unchanged: caches
already hold individual lines in I, S or M.

## Rules

A demand looks up the region table by region number, as region mode does. If
the region has no entry, one is allocated with every line U. Then the
[demand transition table](../protocol.md#demand-transitions) applies with the
**target line** as the tracked unit, using that line's mask and M bit.

| Rule | Region mode today | Sectored |
| --- | --- | --- |
| Unit a transition reads and writes | The region's state and mask | The target line's M bit and mask |
| GetS of a line nobody holds, in a region b uses | Region S: GrantS. Region M, {b}: ProbeS(REGION) to b first, then GrantS | No probe. `read_grant` decides: `shared` gives S, `exclusive` gives M |
| Region owner's miss on another line | GrantM, no probe, even for a GetS (the M, a row) | That line's own state decides, as for any agent |
| Demand probe | REGION scope, to every agent in the region mask; each loses or downgrades all its lines of the region | LINE scope, target line only, to that line's sharers |
| Upgrade, or GetM on an S copy | ProbeI the region's other sharers; the requester's other S lines of the region are promoted to M | ProbeI the target line's other sharers; no promotion |
| Release | The last-line bit decides whether the agent leaves the region mask | Clear the agent's bit in the victim line's mask (and the M bit); the last-line bit is ignored, as in dual mode |
| Freeing the entry | The region mask is empty | Every line's mask is empty |
| Replacing the entry | REGION-scope ProbeI to every agent in the mask | REGION-scope ProbeI to every agent in any line's mask; unchanged in form |
| Forwarding | A dirty non-target line in the probe's scope goes back as ProbeData | A demand probe's scope is the target alone |

Why each is correct, or what it costs:

- **Grants and probes.** Each line has its own exact sharer set, so the
  line-mode argument holds line by line: a writer invalidates exactly the
  other holders of that line, and a reader downgrades only its M owner.
  Region mode had to probe the region because its one mask could not say who
  held which line.
- **REGION scope survives only for replacement.** A victim entry is the only
  thing covering any copy of any of its R lines, so every agent it names must
  drop all its lines of the region. One REGION ProbeI per agent does that; the
  agent returns ProbeData per dirty line and one ProbeDone, as today. It never
  forwards, like every replacement probe. Under `notify` each probed agent
  holds at least one line, so `empty_probe_targets` stays 0.
- **Releases.** The directory now knows which lines each agent holds, so the
  cache's last-line bit tells it nothing new. Region mode needed the bit
  because the entry "has no per-line resident/dirty bitmap"
  ([protocol](../protocol.md#states-and-data-authority)).
- **No promotion, no coarse M.** Region mode's promotion and its owner row
  are permissions the *region* state grants. Sectored has no region state, so
  they go. That removes a benefit as well as a cost: see
  [expected results](#expected-results).
- **Silent evictions.** As in line mode: a line's mask may name an agent that
  dropped its clean copy, and a probe to it returns only ProbeDone.

### Message sequences

Start: a holds G0 and G1, both written. Region mode has G at M, {a}. Sectored
has G0 at M, {a}, G1 at M, {a}, and G2 and G3 at U.

**b's GetM of G3.**

- *Region mode:* ProbeI(REGION G) to a. a sends G0 and G1 as ProbeData (two
  MemWrites), invalidates both, and sends ProbeDone. MemRead, GrantM; G
  becomes M, {b}. Two false invalidations; a's next use of G0 or G1 is a miss.
- *Sectored:* G3 is U, so no probe. MemRead, GrantM; b writes and sends
  Commit; G3 becomes M, {b}. a keeps G0 and G1.

**b's GetS of G0** (from the sectored state above).

1. G0 is M, {a}: ProbeS(LINE G0) to a.
2. a sends G0 as ProbeData (MemWrite, MemAck), keeps it S, and sends
   ProbeDone. G1 stays M and dirty at a; region mode would have written it
   back and downgraded it too (a collateral downgrade).
3. MemRead, MemData, GrantS; b reads and sends Commit.
4. The directory publishes G0 at S, {a, b} and sends CommitAck.

**a's write to G0, now S** (`upgrade_grant: permission`). Upgrade; G0 is
S, {a, b}, so ProbeI(LINE G0) to b, ProbeDone; GrantM without data; G0 becomes
M, {a}. No other line of a's changes state.

**a replaces G1** (PutM). MemWrite, MemAck; G1's mask and M bit are cleared;
ReleaseAck. The entry stays, because G0 and G3 are still tracked.

**Replacing G's entry.** The masks name a (G0) and b (G3). ProbeI(REGION G)
to a, then to b, in agent order; each writes back its dirty lines, invalidates
its lines of G, and sends one ProbeDone. Then the slot is reused.

## How it differs from dual mode

| | Dual mode | Sectored |
| --- | --- | --- |
| A region one agent uses | One region entry: owner and R presence bits | One entry: R * (A + 1) bits, most of them unused |
| A line a second agent touches | A split: a new line entry with a full tag | Two bits change in the entry that exists |
| Tables | Region table and line table (or MGD's pool) | Region table only |
| Region-level permission | The owner gets M on every line of its region | None |
| Owner bypass | Possible: the region entry names one owner | No region permission to hand out |
| Per-line states | Region lines are M; line entries are U, S or M | U, S or M for every line |

Entry sizes with one set (bits; the stored tag shrinks with more sets):

| Sizes | Line | Region | Dual region | Sectored |
| --- | --- | --- | --- | --- |
| A = 2, R = 4 (`default.yml`) | 31 | 29 | 30 | 37 |
| A = 5, R = 16 (headline) | 34 | 30 | 42 | 119 |

By this arithmetic, at the headline sizes a private region costs dual 42 bits
and sectored 119. Each shared line adds a 34-bit line entry to dual and
nothing to sectored, so sectored is smaller once three or more lines of a
region are shared. At A = 2, R = 4 it is smaller after one. The comparison
therefore depends on R and A, and must be run at the headline sizes as well
as the small ones.

## Invariants

These replace region mode's lines of
[verification](../protocol.md#reset-errors-and-verification) when sectored is
on:

- Each line of a valid entry is U (empty mask), S (M bit clear, mask not
  empty), or M (M bit set, exactly one mask bit).
- A valid entry has at least one line with a mask bit set.
- With `notify`, every agent in a line's mask holds that line. Today's rule is
  weaker: it holds at least one line of the region.
- No demand probe has REGION scope, so `false_invalidated_lines` and
  `collateral_downgraded_lines` are 0.
- A cached line goes from S to M only by its own grant: no promotion.

Unchanged: M excludes any other copy of the line, S data equals memory, every
copy is covered, one dirty holder.

## Configuration, storage and counters

One region-mode field, inactive but validated in other modes:

| Field | Allowed values |
| --- | --- |
| region_entry | `coarse` (off: today's region mode) or `sectored` |

Every file in `configs/` gains one `region_entry: coarse` line (staging needs
Elliot), results gain one configuration field, and `dgc_cfg_sv` and `dgc_open`
reject `sectored`. `directory_region_entries` and `directory_region_ways` size
the table as today.

**Storage.** A sectored slot is a valid bit, the region tag, and A + 1 bits
per line:

```text
region, sectored: E * (1 + T'_R + R * (A + 1))
```

The filters report priced the entry higher because it kept region mode's 2
state bits and A-bit mask as well: 41 bits at the small sizes and 96 more
than a region entry at the headline sizes (126 by my arithmetic). They are
dropped here: they can be derived from the line bits and no rule reads them.

**At equal budget** sectored gets the largest whole number of sets within B,
as region mode does. Computed with the
[budget rule](../metrics.md#storage-budgets), not run:

| Budget | Line L | Region E | Dual L + E | Sectored E (lines covered) |
| --- | --- | --- | --- | --- |
| `workloads-v2` x1 (3,328 bits) | 128 | 136 | 56 + 64 | 100 (400) |
| `workloads-v2` x0.5 (1,728 bits) | 64 | 68 | 28 + 32 | 48 (192) |
| `agents4-tiny` x1 (1,440 bits) | 48 | 48 | 20 + 24 | 32 (128) |
| Headline x1 (753,664 bits) | 32,768 | 39,664 | 15,072 + 11,408 | 6,784 (108,544) |

"Lines covered" is E * R, reached only if every line of every tracked region
is in use. At the headline budget a sectored entry costs 111 bits and a line
entry 23, so sectored tracks more cached lines than line mode only where
regions average five or more lines in use at once; at `workloads-v2` x1 the
break-even is two of four. `compare_modes.py` would run it as mode
`region_sectored`, beside `region`.

**Counters.** No new counters. Existing ones that change meaning with
sectored on:

- `false_invalidated_lines`, `collateral_downgraded_lines`, and the miss
  causes `false_invalidation`, `collateral_downgrade` and `region_sharer` are
  0 by construction. Report them as "none possible", not as a measured win;
  the measured result is what the larger entry costs.
- `sharer_present` and `shared_grant` follow the line-entry rule, read from
  the target line's mask.
- `bypass_eligible_lookups` is 0 by definition, as in line mode: there is no
  region permission a buffer could hold. Coarse region mode reports 21-75% of
  lookups at x2.
- `region_directory_evictions` and `peak_region_entries_live` keep their
  meaning. Copies lost per evicted entry is
  `invalidated_lines.directory_replacement` over `region_directory_evictions`.
- `tracking_bits` uses the formula above.

## Expected results

Predictions to check, not results:

- Region mode's false-invalidation misses go to 0 (for example
  `partitioned_reuse` 36, `llm_serve_paged` 135, `taskq_steal` 46 per 1,000).
- With enough storage, sectored equals line mode exactly (the check under
  [What it is](#what-it-is)). So its plateau is line mode's, and the question
  it answers is the smallest sufficient budget.
- Region mode's lead on `llm_serve_paged` (227 coherence-caused misses
  against line's 303 at x2; 30 permission-coherence misses against 121 at
  x1) may disappear. The
  [results](../../results/README.md#workloads-v2) read that lead as promotion
  granting a whole region without a miss, and sectored has no promotion. If
  sectored returns to about 303, that reading is confirmed.

How to read the comparison at equal bits:

| Compare | Same | Different | So a gap means |
| --- | --- | --- | --- |
| Sectored and line | Per-line rules | One tag per region; region-sized victims | What tag sharing alone buys or costs |
| Sectored and dual | One tag per region | Dual's compact private entry, its splits and line entries, its region-level M | Whether dual needs private regions, or tag sharing explains it |
| Sectored and region | Table and victims | Per-line state against coarse state | What coarse state costs (false invalidations) and buys (reach, promotion) |

## Tests

**Directed traces**, hand-counted in
[workloads/tests](../../workloads/tests/README.md) before running:

1. A write to an unused line of another agent's region: no probe (the first
   sequence). The existing
   [false-invalidation trace](../../workloads/tests/README.md#false-invalidation)
   replayed sectored should show 0.
2. A read of one dirty line while the holder has another dirty line in the
   region: one ProbeS, one writeback, no collateral downgrade.
3. An Upgrade with another sharer on the target and the requester holding
   other S lines of the region: no promotion, and its later write to those
   lines misses.
4. Under `exclusive`, a read of an unused line in a region another agent uses
   gets M; under `shared` it gets S.
5. Releases: one that leaves the entry, and the one that empties and frees it,
   with the last-line bit ignored.
6. Entry replacement with two agents holding different lines, one dirty: a
   REGION ProbeI to each.
7. `forward`: a dirty target forwarded, with another dirty line of the region
   left alone.
8. `silent`: a stale line mask, then a probe that finds nothing.
9. Three agents sharing one line while a fourth owns another line of the
   region: probes go only to the three.
10. The existing region test traces replayed sectored, with the changed counts
    worked out.

**Off values:** every existing trace and config matches today's runner once
the new field is removed.

**Property tests**, replaying the test traces and `random` presets (`silent`,
`forward`, `exclusive`, `permission`; 2 and 4 agents):

- invariants and the byte scoreboard every record;
- in a run where neither evicts a directory entry (fully associative tables
  with an entry for every unit touched), cache states, read data and shared
  counters equal line mode's on the same trace;
- with `region_lines: 1` and the region table sized as the line table, the
  whole run equals line mode's, evictions included (the table counters appear
  under their region names).

## Effort and order

1. **Specs and a decision record** (0.5 day), accepted by Elliot before code.
   Wait for the owner-bypass agent to finish with the specs and `model/`.
2. **Model** (about 1 day): per-line state inside the region entry, the line
   transition applied to it, LINE-scope demand probes, the release and free
   rules, replacement probes to the union of masks, miss-cause
   classification from the line's mask, invariants; the tests above.
3. **`compare_modes.py`** (0.5 day): the formula, the `region_sectored` mode,
   and a run at the small and headline sizes.

Independent of the MGD variant
([plan](2026-11-15-mgd-dual-variant.md)): this touches region mode, that one
dual mode. Together the two add four configuration fields.

## Decisions (Elliot, 2026-11-15)

- **1. Entry format:** A + 1 bits per line, no region state.
- **2. Region-level permission:** none (no promotion, no owner row).
- **3. Replacement:** one REGION probe per agent, region mode's probe
  unchanged.
- **4. Field or mode:** the region-mode field `region_entry`, off value
  `coarse`.
- **5. Sizes:** `workloads-v2` and `agents4-tiny`, plus one run at the
  headline sizes.
- **Spec to code:** Elliot allows implementation to start from a spec
  written strictly from these answers, unless the spec agent or the review
  finds a correctness problem or a needed departure.

## Open questions for Elliot

1. **Entry format: A + 1 bits per line and no region state?**
   - *Recommendation:* yes (37 and 119 bits at the two sizes).
   - *Why:* empty mask already means U, and nothing reads a region state.
   - *Case for the other:* keeping region mode's state and mask (41 and about
     126 bits, the filters report's format) lets the entry be read as "a region
     entry plus line bits", and keeps the union of sharers at hand for the
     replacement probe. Two state bits per line (R * (A + 2)) would copy a
     line entry literally.
2. **Keep any region-level permission?**
   - *Recommendation:* no. No promotion and no owner row.
   - *Why:* it keeps the variant equal to line mode per line, which is what
     makes it a clean control, and the equality check above is a strong test.
   - *Case for the other:* region mode's promotion is the likely source of
     its `llm_serve_paged` lead, and sectored gives it up. Promoting only
     lines whose mask names the requester alone would be safe, but the grant
     would have to carry an R-bit vector saying which.
3. **Replacement: one REGION probe per agent?**
   - *Recommendation:* yes, region mode's replacement probe unchanged.
   - *Why:* the fewest messages, and no new probe form.
   - *Case for the other:* LINE probes per line and sharer would let dual and
     sectored replacement be compared message for message, since dual sends
     one ProbeI per present line.
4. **A field of region mode, or a fifth mode?**
   - *Recommendation:* the field `region_entry`, off value `coarse`.
   - *Why:* it reuses region mode's table, sizes and replacement, and the off
     value reproduces region mode with no other change.
   - *Case for the other:* per line it behaves as line mode, so "region mode"
     on a result may mislead a reader; a `sectored` mode value would name it
     in every result's `mode`.
5. **Which sizes?**
   - *Recommendation:* the small experiments (`workloads-v2`, `agents4-tiny`)
     and one run at the headline sizes (A = 5, R = 16).
   - *Why:* entry cost grows as R * (A + 1), so the small sizes flatter
     sectored: 37 bits against dual's 30 there, 119 against 42 at the
     headline sizes.
   - *Case for the other:* small runs alone take about a minute and may
     already settle the tag-sharing question for the report.

## Standard or new

- **Standard:**
  - One tag with per-line state: sector caches ([recalled]: the IBM
    System/360 Model 85 cache; Seznec's decoupled sectored caches, ISCA 1994).
  - The per-line rules: the MSI directory protocol of line mode, as in the
    Primer.
  - Tracking each block's full sharer list inside a region entry is the
    storage reference Basu et al. compare against (TR-1798 §1 [read]: their
    hybrid entry "uses less state (e.g., 2,158 rather than 3,264 kilobits for
    16 nodes)" than it). Their own entry keeps one sharer or owner per block
    plus one sharer vector for the region.
  - The coarse entry this replaces: HSC's region directory, where "the entire
    region is marked as shared" once one block is (§4.1 [read]).
- **Not a source for this:** the filters report cites segment directories
  (MGD's reference 9). MGD §6 [read] lists them among formats that shrink the
  *sharer* field of an entry, not as tag sharing across lines.
- **New:** nothing in the mechanism. The use is new here: an equal-bit control
  that separates tag sharing from private-region tracking in dual's results.
- **Project simplifications:** REGION-scope replacement probes; no
  region-level permission; serialized operations.

Check your understanding: a and b each hold two different lines of G, all
four dirty. In region mode, why can that state not exist? In sectored mode,
what does replacing G's entry send?
