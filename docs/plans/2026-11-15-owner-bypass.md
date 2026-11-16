# Owner Bypass and Recently-Split Filter Plan

Status: draft; Elliot's decisions so far are under
[Decisions](#decisions-elliot-2026-11-15). Nothing here is accepted as
specification or implemented.
Covers [IMPROVEMENTS.md](../../IMPROVEMENTS.md#after-the-novelty-review)
items 39 and 40, from the [filters report](2026-11-15-novelty-review/7-filters-and-other-ideas.md#owner-bypass-idea-1).
It would change the [protocol](../protocol.md#dual-grain-mode),
[configuration](../configuration.md) and [metrics](../metrics.md).

## Goal

A dual region's owner skips the directory on its own misses, like HSC's region
buffer (Power et al., MICRO 2013, §4.1-4.3), using dual's existing region entry
(MGD §3.3). An aged filter of recently split regions steers allocation and
withholds grants. Model first; off values reproduce today's results. Examples: R = 4, region G = lines G0-G3, owner
a, another agent b.

## Part 1: owner bypass

### State

- **Agent:** a bypass table per agent, `owner_bypass_entries` entries and
  `owner_bypass_ways` ways, set = region number mod sets. An entry is a valid
  bit and a region tag. It uses `replacement`, touched on a bypass hit and an
  install. A victim is dropped silently, which is safe: a missing tag only
  sends misses down the normal path.
- **Directory:** each dual region entry gains a 2-bit `bypass` state.
  - **none:** as today.
  - **granted:** a grant is outstanding. The owner may hold the tag, and
    lines the presence bits don't show ("unseen" lines). No line entry tracks
    any line of the region.
  - **revoked:** the owner holds no tag but may hold unseen lines.

### Grant

The directory decides when the "Neither" row allocates a region entry for a.
It grants when three things hold: bypass is on, the recently-split filter is
negative, and no line entry tracks any of the region's R lines. That last
check is R line-table searches, one per set, because consecutive lines map to
consecutive sets.

Line entries outlive region entries. Suppose a split made G1's entry S, {b},
and G's region entry was then evicted. a's next GetS of G0 takes "Neither", and
a grant there would let a bypass G1 and install M beside b's copy. The filter
can't do this check, because aging gives it false negatives.

The GrantM carries a grant bit; a installs the tag, and the entry becomes
granted at Commit. An owner whose tag was dropped is re-granted at its next
directory miss on a granted entry. None and revoked entries are never granted.

### Bypass path

On a data miss (target I) with a tag hit, the cache releases any victim, then
sends MemRead (its requester and next transaction ID) straight to memory.
Memory answers MemData. The cache installs M clean, as for a region GrantM,
and performs the access. The operation completes there: no GetS/GetM, grant,
Commit or CommitAck, and the directory records nothing.

Memory is current: a granted region has no line entries, so any other agent's
access is a split, which revokes first; the only possible holder is a, which
is missing the line. Permission misses never bypass: dual region lines are M,
so an S copy has a line entry.

### Releases, and why the entry stays

The owner's PutS or PutM for a line with no line entry, in a granted or revoked
entry, is accepted: write any data, clear the presence bit if set, and send
ReleaseAck.

Such an entry is **not freed when its bits empty**. Suppose a holds G0 (bit
set) and G2 dirty (bypassed, bit clear), and evicts G0. Today the empty vector
frees the entry. b's GetM of G2 then takes "Neither": the directory allocates
b's own region entry, reads stale memory, and sends GrantM. That gives two M
copies, and b reads old bytes. Other unmatched releases stay errors.

Instead, any owner release with region mode's last-line bit set (computed over
the region) frees the entry: it proves the owner holds nothing else in G, and
the owner drops its tag as it sends it. Otherwise only region replacement,
which sweeps, frees the entry.

An entry lingers when the owner's last line goes silently or to a split's
ProbeI. Ownership then can't migrate. Each line b touches becomes a split, with
an empty probe and S instead of E, until a sweep. Today b would get its own
region entry
([test case](../../workloads/tests/README.md#owner-release-then-another-agents-own-region-entry)).

### Revocation

**Split** of a granted or revoked entry (b's GetS or GetM, no line entry):

1. Allocate the line entry, as today.
2. Start it as M, {owner} whatever the presence bit says; clear the bit.
   `split_owner_transfers` still counts only a set bit (directory state); a
   clear-bit split counts in `bypass_split_probes`.
3. Apply the line transition. Its probe to the owner carries a revoke bit if
   granted; the owner drops the tag, processes the line, then sends
   ProbeDone. The entry becomes revoked at Commit.
4. Don't free the region entry.

**Region replacement** of a granted or revoked victim sends the owner one
LINE-scope ProbeI per region line, in address order, skipping lines a line
entry tracks. The probes carry revoke if granted, and the owner drops its tag
before its first ProbeDone. A granted victim gets exactly R probes; a revoked
one gets R minus its line-entry lines, found by R line-table searches. Sweep
probes never forward, and dual still sends no REGION probe.

### Interactions

| Feature | Effect |
| --- | --- |
| Silent evictions | Bypassed clean victims follow `clean_eviction`. Under `notify`, a PutS is an accepted unseen release |
| Exclusive grant | In a bypassed entry, b's GetS of a line a doesn't hold gets S, not E, after an empty ProbeS; b's later write is a `sharer_present` miss |
| Forwarding | A split may find an unseen dirty target, which is forwarded as today. Bypass reads never forward |
| Upgrade, line precedence | Upgrades never bypass; a granted region has no line entries to skip |
| `tree_plru` | Bypassed misses don't touch the region entry, so an active region looks idle and is evicted sooner |

### Invariants

Changed:

- Every cached copy is covered by one of three things: a line entry, a set
  presence bit, or the holder's own granted or revoked region entry with no
  line entry for that line.
- With bypass on, registration is covering even under `notify`, using
  [`silent`](../protocol.md#silent-clean-evictions)'s stale-registration rules.
- Only an entry in state none must keep a set presence bit.

New:

- A tag for G implies G's entry is valid, owned by that agent, and granted.
- A granted region has no line entries, so only its owner holds its lines
  (only splits create one there, and every split revokes).

### Message sequences

Start: G is granted with presence {G0}. a holds G0, plus G1 dirty from a
bypass.

**b's GetS of G1** (a split):

1. G1's entry starts as M, {a} (bit clear, but granted); ProbeS(G1, revoke)
   goes to a.
2. a drops G's tag, sends G1 as ProbeData (MemWrite, MemAck), keeps S, and
   sends ProbeDone.
3. MemRead, MemData, GrantS; b reads and sends Commit.
4. The directory publishes S, {a, b} and revoked, and sends CommitAck.

With `forward`, a sends FwdData instead. Under today's rule the entry would
start in U, so b would read stale memory, which the scoreboard catches.

**b's GetM of G3, which a doesn't hold.** The split makes M, {a}, and the
ProbeI gets only a ProbeDone (`empty_probe_targets` +1). Then MemRead and
GrantM, and the entry becomes M, {b}.

### Non-goal: concurrency

Serialized, a revoke always precedes any conflicting grant, with no bypass
read in flight. Concurrently, a bypass MemRead could race a split's revoke,
the race HSC must handle (§2.2 motivates MSHRs for "races with competing CPU
requests"; §4 doesn't say how). The RTL asserts no revoke during a bypass
read.

## Part 2: recently-split filter

**Structure.** `split_filter_bits` m bits in two banks of m/2, one hash:
index = region number mod (m/2), a bit slice that is cheap and
hand-countable. A split's Commit sets the bit in the current bank; a query ORs
the banks. After every `split_filter_period` N insertions the older bank is
cleared and becomes current, so a split region is remembered for at least N
and at most 2N - 1 insertions.

**Consulted at:**

1. The "Neither" row. A positive allocates a line entry (the line-mode
   transition from U) instead of a region entry, so no grant is made. Its
   victims are `directory_replacement`, which changes the metrics rule that
   dual line-table victims are always `split_replacement`.
2. Every grant and re-grant. A positive withholds it.

**Why false positives are safe.** Each answer picks between legal paths: a
line entry is valid for any untracked line, and a grant is optional. A
grant's safety rests on the exact line-table check, not the filter. Its
m + p(N) bits count in `tracking_bits`.

## Configuration, storage and counters

Dual-mode fields, inactive but validated elsewhere:

| Field | Allowed values |
| --- | --- |
| owner_bypass_entries | 0 (off), or a positive multiple of the ways: entries per agent |
| owner_bypass_ways | Positive; a power of two under `tree_plru` |
| split_filter_bits | 0 (off), or a power of two ≥ 2 |
| split_filter_period | Positive integer N |

Every file in `configs/` gains four off-value lines (staging needs Elliot);
results go from 19 to 23 configuration fields; `dgc_cfg_sv` and `dgc_open`
reject nonzero `owner_bypass_entries` or `split_filter_bits`.

**Storage.** g = 2 with bypass on and f = m + p(N) with the filter on; each is
0 otherwise.

```text
dual: L * (1 + T'_L + 2 + A) + E * (1 + T'_R + p(A) + R + g) + f
bypass_table_bits = A * N_b * (1 + T_R - floor(log2(N_b / W_b)))
```

On `default.yml`, dual's 616 bits become 624 with bypass and 692 with m = 64,
N = 16; a 16-entry, one-set table is 400 bits per agent. At equal budget each
dual table gets (B - f) / 2; the charged variant also subtracts
`bypass_table_bits`.

**Counters** go in a `bypass` object under `model_only_counters`. Each is 0
when off, and none enters the RTL comparison until the RTL implements it.

| Counter | Counted at |
| --- | --- |
| bypassed_misses | Each data miss served by bypass |
| bypass_grants / bypass_grants_refused | GrantMs with the grant bit / allocations blocked by a line entry |
| bypass_revocations | `split` and `region_replacement`: granted entries revoked or replaced |
| bypass_split_probes / bypass_sweep_probes | Owner probes sent only because the entry was bypassed (bit clear) |
| bypass_unseen_releases / bypass_table_evictions | Accepted clear-bit releases / tags dropped for capacity |
| split_filter_hits | `line_allocations` and `withheld_grants` |

Effects on existing counters:

- Lookups fall; misses and `memory_line_reads` don't.
- Miss causes sum to lookups plus `bypassed_misses`, and a bypass fill records
  FilledM.
- Bypass MemRead and MemData are `coherence` traffic on the memory links, as
  in software mode. A bypass MemRead consumes a requester ID.
- The grant and revoke bits use free opcode values, so no header bytes change.
- `empty_probe_targets` can be nonzero under `notify`.

**Held equal:** caches, traces, seeds, grant and options, and directory bits
with g and f charged. Report the agent tables separately, plus one charged
variant. Run `notify` and `silent`, and show probe messages and
`empty_probe_targets` beside lookups.

## Tests and success criteria

**Directed traces**, hand-counted in [workloads/tests](../../workloads/tests/README.md):

1. A grant, then three bypassed misses: 1 lookup and 4 MemReads.
2. A split of an unseen dirty line on a read, with and without `forward`.
3. A split on a write to an unheld line: an empty ProbeI. Under `exclusive`,
   b's GetS of such a line gets S.
4. The owner's miss after revocation.
5. Unseen PutM and PutS; a bitless entry survives; a last-line release frees
   it; b's misses on a lingering entry each split.
6. A sweep of a granted entry, and of a revoked entry with a line entry.
7. A grant refused over a live line entry.
8. A tag dropped for capacity, then a re-grant.
9. An Upgrade by the owner of a split line.
10. A silent eviction of a bypassed line, then a split.
11. Filter: a line allocation on a positive, aging, and an aliased false
    positive.

**Off values:** every existing trace and config matches today's runner, once
the new fields and the `bypass` object are removed.

**Property tests:** replay the test traces and `random` presets with bypass
and the filter on (small E and tables, N = 1; `silent`, `forward`,
`exclusive`). Check the invariants and scoreboard every record, read data
equal to a bypass-off run, and lookups + `bypassed_misses` = misses.

**Success.**

- *Before building:* the bound is the owner-row count under conservative
  presence: lookups finding the requester's own region entry and no line
  entry, whatever the bit.
  - Today's [bypass-eligible rule](../metrics.md#bypass-eligible-lookups)
    counts dual lookups only on a set bit, so it is 0 under `notify`.
  - Another agent is revising that rule. Use its revision if it counts the
    owner row; otherwise stage 0 adds that count.
  - Build if it exceeds about 10% of lookups on round 3's workloads. It isn't
    strict: an entry kept past empty presence lets revisits bypass that the
    baseline counts as "Neither".
- *After building:*
  - `bypassed_misses` reaches most of the bound when the table has at least E
    entries.
  - The cache-directory messages saved exceed the probes added.
  - `scripts/latency_estimate.py` shows lower modeled latency across the
    whole coefficient sweep. Its lookup and link coefficients already price
    the saving.

## Effort and order

1. **Specs and a decision record** (0.5 day), accepted by Elliot before code.
2. **Model stage 0:** a frozen-runner baseline, plus the bound if still
   needed; decide from it.
3. **Stage 1, bypass:** 1-1.5 days, tests 1-10. Done when the model tests pass
   and `make rtl-test` is unchanged, since every RTL config gains the new
   fields.
4. **Stage 2, filter:** 0.5 day, test 11.
5. **`compare_modes.py` storage and the charged variant:** 0.5 day.
6. **RTL** (+4-5 days, only if stage 1 justifies it): grant and revoke bits
   in `grant_t` and `probe_t`; in `dgc_line_cache.sv` the table, bypass
   branch, memory port and region last-line bit; a memory mux in
   `dgc_line_top.sv` (memory sits only behind the directory today); in
   `dgc_line_dir.sv` the state, R-step searches, unseen releases and
   always-probe splits; a DPI bypass-table call; assertions and presets.

## Decisions (Elliot, 2026-11-15)

- **Scope:** build the owner bypass in the model only. The recently-split
  filter (Part 2) and the RTL are deferred.
- **1. Grant state:** two bits (none, granted, revoked).
- **2. The sweep:** one REGION-scope ProbeI to the owner with an R-bit
  exclusion mask of the lines a line entry tracks, instead of the LINE
  probes above. The owner handles it as a region-mode REGION probe
  (ProbeData per dirty line, then one ProbeDone), keeping masked lines. The
  mask counts in that probe's header bytes. This adds a message field, which
  matters only for the deferred RTL. Supersedes the "Region replacement"
  paragraph under Revocation.
- **3. Resync:** none for now; measure `bypass_split_probes` on lingering
  entries and add it only if that cost is large.
- **4. Link class:** bypass MemRead and MemData count on the existing memory
  links, as in software mode; no new class or coefficient.
- **5. Filter uses:** deferred with the filter. Recommendation when it is
  built: both; a grant-only variant only if line allocation hurts.

## Standard or new

- **Standard:** HSC's region buffer (§4.1-4.3, read); CGCT's direct-to-memory
  region array (Cantin et al., ISCA 2005, per the prior-work report);
  RegionScout's NSRT (recalled); CXL device bias (snippet); back-invalidation
  (MGD §3.2.3); Bloom filters that only add work (JETTY, Tagless).
- **New, to our knowledge:** DgD's private-region entry as the bypass
  permission, which MGD §7 leaves open ("whether DgD's region-level
  information can enable other optimizations"), with conservative presence,
  splits as revocations, and filter gating.
- **Simplifications:** serialized operations; silent tag drops (HSC's buffer
  is inclusive of its cache); no per-line bits in the agent table.

Check your understanding: why must the first sequence's split probe a, though
G1's bit is clear?
