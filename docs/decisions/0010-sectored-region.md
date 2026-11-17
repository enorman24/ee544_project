# 0010 — Sectored region entries (model only)

Date: 2026-11-15. Status: **accepted, implemented** (2026-11-15, Elliot's
answers; spec-to-code permission). Elliot answered the five
questions of the [plan](../plans/2026-11-15-sectored-region.md) ("Decisions");
this record turns the answers into rules.
The rule text is in [the protocol](../protocol.md#sectored-region-entries),
[configuration](../configuration.md#fields), and metrics
([counters](../metrics.md#sectored-region-counters),
[storage](../metrics.md#sectored-region-storage)); this record gives the
reasons, the alternatives, and the tests. It covers
[IMPROVEMENTS.md](../../IMPROVEMENTS.md#after-the-novelty-review) item 42.

## Context

Region mode ([0004](0004-region-mode-acceptance.md)) keeps one U/S/M state
and one agent mask per region. Sharing one line therefore probes the whole
region: the other lines are downgraded (collateral downgrades) or invalidated
(false invalidations). In the
[workloads-v2 results](../../results/README.md#workloads-v2), region mode's
false-invalidation data misses are 36 to 135 per 1,000 records in four
two-agent workloads at budget x2.

Dual mode ([0005](0005-dual-mode-acceptance.md)) saves storage in two ways at
once: one tag covers a region, and a private region needs only an owner and
presence bits. A comparison of dual with line mode cannot say which of the
two its results come from. A sectored entry has the first and not the second:
one tag per region, but full line-mode state for every line. Comparing the
three at equal bits separates tag sharing from private-region tracking.

0004's Region entry row kept per-line bits out of the entry ("blurs region
mode into a hybrid"). This record adds them as an option of region mode;
`coarse`, the off value, keeps 0004's entry and every 0004 rule unchanged.

## Decision

Rows 1-5 are Elliot's answers; the rest are rules the plan fixes.

| # | Topic | Rule | Alternatives considered |
| --- | --- | --- | --- |
| 1 | Entry format | Valid bit, region tag, and for each line an A-bit sharer mask and one M bit: A + 1 bits per line, no region state or mask. U is an empty mask with the M bit clear | Keeping region mode's 2 state bits and mask as well (41 and about 126 bits at the two sizes): reads as "a region entry plus line bits" and keeps the union of sharers at hand for replacement, but no rule reads them. Two state bits per line (R * (A + 2)): copies a line entry literally |
| 2 | Region-level permission | None: no promotion and no owner row. Per line the rules are line mode's, so results per line equal line mode's; the [line equivalence](../protocol.md#sectored-invariants) is a required test | Promoting only lines whose mask names the requester alone: safe, but the grant would carry an R-bit vector. Region mode's lead on `llm_serve_paged` likely comes from promotion, and sectored gives it up |
| 3 | Replacement | One REGION-scope ProbeI to each agent named in any line's mask, in agent-ID order; region mode's replacement probe unchanged | LINE probes per line and sharer: comparable message for message with dual's per-present-line probes, at more messages and a new probe pattern |
| 4 | Field or mode | The region-mode field `region_entry: coarse \| sectored`, off value `coarse`; inactive but validated in other modes. Results keep `mode: region` | A fifth `mode` value: names the variant in every result's `mode`, since per line it behaves as line mode, but duplicates region mode's table, sizes and replacement |
| 5 | Sizes | `workloads-v2` and `agents4-tiny`, plus one run at the headline sizes (A = 5, R = 16), because the entry costs R * (A + 1) bits | Small sizes only: 37 bits against dual's 30 there, 119 against 42 at the headline sizes, so the small sizes alone flatter sectored |
| 6 | Demand | The demand transition table applied to the target line's bits; LINE-scope probes to that line's other sharers. Every protocol option acts per line | Region-scope probes with per-line bits used only to skip agents: still downgrades or invalidates lines nobody asked for |
| 7 | Release | Clear the releaser's bit and the line's M bit; free the entry when every mask is empty. The last-line bit is sent and ignored. A release from an agent not in the line's mask is an error | The last-line rule (0004): coarser than what the entry now knows |
| 8 | Scope | Model only. `dgc_cfg_sv` and `dgc_open` reject `sectored`, naming the field | Model and RTL together: about 2 more days before knowing what the control shows |
| 9 | Invariants | Legal per-line encodings; a valid entry tracks a line; per-line coverage; exact per-line registration under `notify`; no REGION-scope demand probe; no promotion | Region mode's region-level checks: too weak to catch a wrong line mask |
| 10 | Counters | None added. The false-invalidation and collateral counters and three miss causes are 0 by construction; miss causes use the line-entry rules; `bypass_eligible_lookups` is 0 by definition | A counter of lines tracked per live entry: derivable from the caches, and not needed for the equal-bit comparison |
| 11 | Storage | `E * (1 + T'_R + R * (A + 1))`; at equal budget the largest region table within B; `compare_modes.py` mode `region_sectored`, reporting E, achieved bits, and E * R as "lines covered" | Reporting entries only: hides that a mostly empty entry still costs every line's bits |
| 12 | Owner bypass | No interaction: the bypass fields are inactive outside dual mode, and a sectored entry has no region permission to hand out | — |

### What it is, and the two real differences

Per line, the rules are line mode's, unchanged; this is a line directory with
shared tags, and the record claims no protocol difference where there is
none. The differences from line mode are:

- **Storage.** A line costs A + 1 bits in an entry that already exists,
  instead of a whole line entry with its own tag. An entry costs R * (A + 1)
  bits however few of its lines are in use.
- **Replacement unit.** One victim drops the tracking of up to R lines, so
  one replacement can invalidate R lines at each of their holders.

That is why row 2's test is strong: with no directory replacement, any
difference from line mode in a cache state, a byte read or a counter is a bug.

### Standard practice or project simplification

- **Standard:** one tag with per-line state is the sector cache organization
  (recalled, not re-read: the IBM System/360 Model 85 cache; Seznec's
  decoupled sectored caches, ISCA 1994). The per-line rules are the MSI
  directory protocol of line mode, as in the Primer. A full sharer list per
  block inside a region entry is the storage reference Basu et al. compare
  their hybrid entry against (TR-1798 §1, read for the plan); their own entry
  keeps one sharer or owner per block plus one sharer vector for the region.
  The coarse entry this replaces is HSC's region directory, where "the entire
  region is marked as shared" once one block is (§4.1, read for the plan).
- **New:** nothing in the mechanism. The use is new here: an equal-bit
  control that separates tag sharing from private-region tracking in dual's
  results.
- **Simplifications:** REGION-scope replacement probes; no region-level
  permission; serialized operations.

## Consequences

- **Specs (applied):** the sections linked above, each marked "accepted, not
  yet implemented", and pointer clauses in the protocol (status, States and
  data authority, the release sentence of Cache behavior, Demand transitions,
  the safety checks), configuration (status, Fields, RTL subset) and metrics
  (status).
- **Specs (on implementation):** drop the "not yet implemented" markers.
  These accepted statements describe coarse region mode or today's runner and
  need a clause or a number changed:
  - [Metrics](../metrics.md): "all 21 effective fields" (22);
    `false_invalidated_lines` and `collateral_downgraded_lines` "are 0 in line
    mode, and in dual mode" (also with sectored entries); the miss-cause rows
    `false_invalidation`, `collateral_downgrade`, `sharer_present` and
    `region_sharer` and the paragraph after them, which say "region-mode"
    where they mean coarse entries; the region-mode bullet of bypass-eligible
    lookups (coarse only).
  - [Configuration](../configuration.md): the status sentence about the
    parser; `region_entry: coarse` joins the values that reproduce the
    two-agent behavior.
  - [Protocol](../protocol.md): the status line; in Direct forwarding, "the
    holder derives the probe's base (the region, in region mode)" and "only
    in a region-mode probe's scope", which hold for coarse entries only (a
    sectored demand probe has LINE scope).
- **Model:** per-line masks and M bits in the region entry; the line
  transition applied to them; LINE-scope demand probes; the release and free
  rules; replacement probes to the union of masks; miss causes classified from
  the target line's bits; the sectored invariants. Config parsing and the
  result's 22 fields. No counter or result key is added.
- **RTL:** `dgc_cfg_sv` and `dgc_open` parse the field and reject `sectored`;
  everything a config field must reach is listed in
  [change these together](../README.md#change-these-together). Nothing else
  changes, so `make rtl-test` stays as it is.
- **Configs:** every file in `configs/` gains `region_entry: coarse` after
  `owner_bypass_ways` (staging needs Elliot). The directed traces set
  `sectored` in the model tests, as the bypass traces set their tables.
- **Scripts:** `run_model.py` and `compare_modes.py` carry the field;
  `compare_modes.py` adds the formula, the `region_sectored` mode and the
  "lines covered" column. Its `directory_tables` must describe the sectored
  entry, since `cacti_estimate.py` reads it.
- **Experiments:** two new experiment files, as `workloads-v2-bypass.yml` did
  for the bypass: the workloads, seeds, grant and budgets of `workloads-v2.yml`
  and of `agents4-tiny.yml`, with modes `line`, `region`, `region_sectored`
  and `dual`. Every budget of both fits at least one sectored set
  ([sizes](../metrics.md#sectored-region-storage)). The headline run is
  [open](#open-question). Hold caches, traces, seeds, grant and options
  equal, and report achieved bits beside every result.
- **Off values:** with `region_entry: coarse`, every existing trace and
  config gives the result of a runner built just before this change, once
  `region_entry` is removed from the `configuration` object.

How to read the comparison at equal bits:

| Compare | Same | Different | So a gap means |
| --- | --- | --- | --- |
| Sectored and line | Per-line rules | One tag per region; region-sized victims | What tag sharing alone buys or costs |
| Sectored and dual | One tag per region | Dual's compact private entry, its splits and line entries, its region-level M | Whether dual needs private regions, or tag sharing explains its results |
| Sectored and region | Table and victims | Per-line state against coarse state | What coarse state costs (false invalidations) and buys (reach, promotion) |

Predictions to check, not results: region mode's false-invalidation misses go
to 0; with enough storage sectored equals line mode, so its plateau is line
mode's and the question is its smallest sufficient budget; region mode's lead
on `llm_serve_paged` (227 coherence-caused misses against line's 303 at x2)
may disappear, which would confirm that the lead comes from promotion.

## Tests

Directed traces, hand-counted in
[workloads/tests](../../workloads/tests/README.md) from the spec sections
before running. Each runs on the named existing config with
`region_entry: sectored` added. G is a region with lines G0-G3 (R = 4), H
another region; CPU is agent 0 and accel agent 1. Where no directory entry is
replaced, the expected counters are those of a line-mode hand count of the
same trace, except `peak_region_entries_live`.

1. **A write to an unused line of another agent's region**
   (`region-default.yml`). CPU writes G0 and G1; accel writes G3; CPU writes
   G0 and reads G1. The accel's GetM sends no probe, and the CPU's last two
   accesses hit: 3 lookups, no ProbeI, `false_invalidated_lines` 0, one live
   entry.
2. **A read of one dirty line beside another** (`region-default.yml`). CPU
   writes G0 and G1; accel reads G0; CPU writes G1, then G0. One
   ProbeS(LINE), one writeback, `downgraded_lines` 1,
   `collateral_downgraded_lines` 0; the write to G1 hits; the write to G0 is
   a permission miss with cause `coherence`.
3. **No promotion** (`region-default.yml` and `region-permission.yml`). CPU
   reads G0 and G1; accel reads G0; CPU writes G0, then G1. The first write
   probes the accel for G0 only. The second is a permission miss with no
   probe (cause `shared_grant`), where coarse mode's promotion makes it a
   hit. Under `permission` both writes are Upgrades granted without data.
4. **An unused line under each read grant** (`region-default.yml` and
   `region-exclusive.yml`). CPU writes G0; accel reads G1, then writes G1;
   CPU writes G0; accel reads G0, then writes G0. Under `shared` the accel's
   read of G1 gets S with no probe and its write is a `shared_grant` miss;
   under `exclusive` the read gets M and the write hits. Either way the CPU's
   second write hits, because G0 was not downgraded. The accel's write to G0
   is `shared_grant` under `shared` and `sharer_present` under `exclusive`;
   `region_sharer` is 0 in both.
5. **Releases** (`region-evict.yml`: 2 cache slots, 2 region entries; change
   sizes if the cases need it and say so). The trace must contain: a release
   whose last-line bit is clear, after which the other agent's GetM of that
   line sends no probe; a release whose last-line bit is set while the other
   agent still holds a line of the region, which leaves the entry valid; and
   the release that empties the last mask, which frees the entry, so the
   slot's next use is not an eviction.
6. **Entry replacement** (`region-one-entry.yml`). CPU writes G0; accel reads
   G1; CPU reads H0. G's entry is the victim: ProbeI(REGION G) to the CPU,
   which writes G0 back, then to the accel; two ProbeDones; after this
   record `invalidated_lines.directory_replacement` 2, one writeback with
   that cause, `region_directory_evictions` 1, `false_invalidated_lines` 0.
   Then CPU reads G0 (H's entry is replaced in turn, so the trace totals are
   3 and 2): the value written at the start comes back, and the miss cause is
   `directory_replacement`.
7. **Forwarding** (`region-forward.yml`). CPU writes G0 and G1; accel writes
   G0; CPU writes G1; accel reads G1. The GetM is forwarded (FwdData, no
   memory access) and G1 is neither written back nor invalidated, so the
   CPU's write to G1 hits. The GetS of G1 is forwarded and written back once.
8. **Silent evictions** (`region-silent.yml`, 2 cache slots, and the same
   with `read_grant: exclusive`). CPU reads G0, G1 and G2, dropping G0
   silently; accel writes G0: a ProbeI(LINE G0) that finds nothing
   (`empty_probe_targets` 1), and the CPU keeps G1 and G2. Under `exclusive`:
   CPU reads G0 and drops it silently; accel reads G0 (an empty ProbeS, then
   GrantS) and writes it: a permission miss with cause `sharer_present`,
   because the stale registration counts, and its ProbeI also finds nothing
   (`empty_probe_targets` 2 in this run). Add the owner's own miss on a line
   it dropped silently: the M, a row, GrantM with no probe.
9. **Three sharers and a fourth agent** (`region-a4.yml`). Agents 0, 1 and 2
   read G0; agent 3 writes G1; agent 0 writes G0; agent 3 writes G1. The
   ProbeIs go to agents 1 and 2 only, in that order, and agent 3's write
   hits.
10. **The region traces replayed sectored**, with the changed counts worked
    out: the twelve `region-*-v1` traces of the README's
    [Region mode](../../workloads/tests/README.md#region-mode) section on
    their configs, and `region-sets-conflict-v1` on `region-sets-rr.yml` and
    `region-sets-plru.yml` (victim choice follows the same touches, and the
    replacement probes are coarse mode's, so these read-only runs equal
    coarse mode's counts).

Property tests replay the test traces and the `random` presets with
`region_entry: sectored` (2 and 4 agents; `silent`, `forward`, `exclusive`,
`permission`; small tables) and check:

- the sectored invariants and the byte scoreboard after every record;
- **line equivalence, no replacement:** with fully associative tables that
  hold an entry for every unit touched, caches, read data and every counter
  equal a line-mode run of the same trace after every record, except the two
  table peaks;
- **line equivalence, R = 1:** with `region_lines: 1` and the region table
  sized as the line table, the whole run equals line mode's, replacements
  included, with the table peak and evictions under the region names;
- the off-value check above.

## Details the plan left open

Filled here from the answers and the accepted rules; none departs from an
answer.

- U is stored with the M bit clear, so each state has one encoding to check.
- A release from an agent that is not in the line's mask is an error, as a
  line-mode release from an unregistered agent is.
- The cache still sends the last-line bit; nothing reads it.
- `region_entry` follows `owner_bypass_ways` in the Fields table and in
  results.
- Under `silent`, miss causes use the line-entry rule (a stale registration
  is `sharer_present`), not coarse region mode's check of the caches. Line
  equivalence requires this.
- The small experiments are new files beside their parents, not new modes in
  the parents, so the saved results of `workloads-v2` and `agents4-tiny` stay
  as they are.

## Open question

**Which workload and budget for the one headline run?** Elliot's answer fixes
the sizes (A = 5, R = 16) but not these, and the five reach and coherence
patterns have no headline presets.

- *Recommendation:* `flag_queue-headline` and `random-headline` on
  `workloads-headline.yml`, one seed, modes `line`, `region`,
  `region_sectored` and `dual`, at budgets x1 and x0.25.
- *Why:* at x1 the sectored table has 6,784 entries, and the largest headline
  footprint (`random-headline`'s 65,536-line pool) is about 4,096 regions. By
  this arithmetic, not a run, sectored may replace no entry at x1, and the
  run would then show only line mode's results without line mode's
  replacements. A smaller budget is where the 111-bit entry costs something.
  `flag_queue` is in `workloads-v2` at the small size, and `random` uses its
  regions sparsely.
- *Case for the other:* one workload at x1 only is the literal answer and
  the cheapest run, and the size table already shows how the entry cost
  scales.

Check your understanding: a and b each hold two different lines of G, all
four dirty. In coarse region mode, why can that state not exist? With
sectored entries, what does replacing G's entry send, and in what order?
