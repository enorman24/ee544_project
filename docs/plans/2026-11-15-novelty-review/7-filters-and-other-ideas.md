# Probe filters, Bloom filters, and ideas from other areas

Labels: **[read]** I read the primary text in this session (repository files,
`scratchpad/novelty/papers/mgd.txt`, and `scratchpad/novelty2/papers/flask.txt` and `rainbow.txt`).
**[csv]** I computed it from `results/mode-compare/raw.csv` (seed 1, exclusive
grant, unless stated). **[snippet]** means I saw only an abstract or search
summary. **[recalled]** means from memory and unverified. Numbers labelled
"guess" are my estimates. No simulation was run.

## Verdicts

**Is a filter novel here? No, not as a mechanism.**
- Every filter family the student might add already exists:
  - snoop and probe filters;
  - JETTY include and exclude filters;
  - RegionScout's CRH and NSRT;
  - the Tagless Bloom-filter directory;
  - non-inclusive directories backed by counting Bloom filters (Flask, HPCA 2015 [read]; Rainbow [read]);
  - Stash, which drops entries for private blocks without invalidating them [snippet];
  - HSC's region buffer, which lets requests bypass the directory.
- The one combination I could not find in print is the second design below. It uses the DgD region owner, which dual mode already records, as a bypass permission held at the accelerator, in the style of HSC's region buffer.
  - MGD names this direction as future work: "consider whether DgD's region-level information can enable other optimizations" (§7 [read]).
  - That design is an exact table, not a Bloom filter. A Bloom filter cannot be used there safely (rule below).

**Would a filter help? On the current traces, very little. One case would improve a lot, and the planned split sweep may fix that case more cheaply.**
- Directory lookups equal private-cache misses in every row, and most misses are capacity misses (diagnosis.md). A filter cannot remove those.
- Directory back-invalidations mostly hit lines that are already dead. In `sparse_gather` at half budget, dual mode has 8,135 directory-replacement invalidations, against 9,939 cache-replacement invalidations in line mode. Yet dual's lookups are only 1% higher (10,689 vs 10,584) [csv]. The back-invalidations replaced evictions that would have happened anyway.
  - `bulk_shared` half, line mode: 4,388 back-invalidations, and lookups of 4,642 vs 4,637 at full budget [csv].
  - `flag_queue`: lookups are 4,352 in every mode and budget [csv].
  - So a filter that only avoids back-invalidations is capped at about 1% on these workloads.
- The exception is `read_shared` at half budget in dual mode: 778 lookups against line mode's 120, and 694 split-replacement invalidations [csv].
  - There, 48 lines are live in both caches, and dual's line table has only 32 entries.
  - A non-inclusive "hidden sharers" filter would bring this run back to about 120-160 lookups (guess).
  - A split that gives the line table at least 48 entries would do the same with no new mechanism (synthesis.md, experiment 1).
  - At equal bits, a properly sized filter loses to simply adding line entries. Flask's rule is about 8 counters × 4 bits = 32 bits per tracked block for a 5% false-positive rate ([read]). That is more than a whole 23-31-bit line entry, which tracks every sharer.
  - The filter earns its bits only as a small, imprecise overflow that turns thrashing into extra probes. At A = 2 an extra probe is one message; at A = 5 it is four.
- The bypass design is the only one that can reduce lookups broadly. Its upper bound is the share of misses that hit the requester's own region entry: up to 3/4 of misses on private streaming regions at R = 4, and 15/16 at R = 16 (guess).
  - Its real benefit is a shorter latency and less directory bandwidth.
  - The model does not time either yet, so the counters would show it only as fewer lookups and fewer directory messages.

**One rule for the student.** A filter answers "maybe" or "definitely not".
- **A false positive is safe only if a positive makes the directory do more work** (send a probe, broadcast, or withhold the exclusive grant). Then a false positive costs a wasted probe and nothing else.
- **A filter whose positive skips work** (skip the directory, skip a probe) **must have no false positives.** Use an exact tag table there. Its negatives may be wrong, because a negative just takes the normal path.
- **The danger in a counting filter is clearing, not insertion.** Decrement a counter only when a copy's removal is confirmed. Silent clean evictions are never confirmed, so a counter can never come down.
- Bloom-filter coherence papers use filters on the "do more" side: JETTY, RegionScout's CRH, Tagless, Flask.

## Survey of mechanisms (one line each)

| Mechanism | What it stores and does | Source |
|---|---|---|
| AMD probe filter (HT Assist); Intel snoop filter (Skylake-SP and later) | Inclusive tables of lines cached by the node or by the L2s (AMD keeps its in part of the L3). They replace broadcast probes, and evicting an entry back-invalidates the copies it tracks | [recalled] |
| Arm CHI HN-F snoop filter (CMN) | A presence vector per RN-F. Arm patents describe precise tracking for a subset plus an imprecise "broadcast to the rest" field, and a snoop filter that moves "progressively from fine to coarse grain" (US 9,990,292) | [snippet] |
| Limited pointers, coarse vector | Dir_iB broadcasts when its i pointers overflow; Dir_iNB invalidates instead (Agarwal et al., ISCA 1988). A coarse vector keeps one bit per group of K agents (Gupta, Weber, Mowry, ICPP 1990) | [recalled]; MGD cites the coarse vector [read] |
| SPACE (PACT 2010); SPATL (PACT 2011) | Sharing patterns stored once in a table, with each entry holding a pointer. SPATL combines SPACE with Tagless | MGD §6 [read]; [snippet] |
| SCD (Sanchez, Kozyrakis, HPCA 2012) | ZCache directory whose entries are limited pointers, or hierarchical vectors for wide sharing | MGD §6 [read] |
| Cuckoo directory (Ferdman et al., HPCA 2011) | Cuckoo hashing cuts conflict evictions, so less over-provisioning is needed | MGD §6 [read] |
| JETTY (Moshovos et al., HPCA 2001) | Per-node filters for incoming snoops in a bus SMP. Exclude-JETTY caches blocks known to be absent; Include-JETTY holds counters for a superset of what is cached. A hit means "must snoop" | [recalled] |
| RegionScout (Moshovos, ISCA 2005) | The CRH is a counting hash of locally cached blocks per region; zero means "not here". The NSRT lists regions known to be cached nowhere else, so requests to them skip the broadcast | [recalled] |
| CGCT region coherence array (Cantin, Lipasti, Smith, ISCA 2005) | A region state per processor. A request to a region it holds exclusively goes straight to memory | critic-prior-work.md (abstract read) |
| Tagless directory (Zebchuk et al., MICRO 2009) | A grid of Bloom filters, one per core per cache set, replaces the tags. A false positive sends an extra invalidation. Small per-set filters avoid counting-filter cost | [snippet], MGD §6 [read] |
| Stash directory (Demetriades, Cho, HPCA 2014) | Entries for private blocks can be evicted without invalidating them. A later miss makes the LLC find the hidden copies, by broadcast | [snippet] |
| Flask (Menezo, Puente, Gregorio, HPCA 2015) | A non-inclusive sparse directory that tracks only actively shared blocks. Eviction sends no invalidation; token counting keeps it correct. A counting Bloom filter per directory entry tracks private tags and filters broadcasts and memory requests. Counter overflow is avoided by invalidating the mapped private sets | [read] abstract and filtering section |
| Rainbow (Menezo et al., arXiv 2002.03944) | A "loosely inclusive" directory: evicting an entry sends no external invalidation. A d-left counting Bloom filter records presence, so most broadcasts are avoided | [read] abstract, §3 |
| Cuesta et al. (ISCA 2011) | The OS or TLB classifies pages as private, and the directory does not track private pages | MGD §6 [read] |
| HSC region buffer (Power et al., MICRO 2013) | A per-L2 buffer of regions for which this cluster holds permission. A miss on such a region goes "directly to memory" without the directory | `hsc.txt` [read] |
| CXL Type-2 bias, CXL 3.0 back-invalidation | Device bias lets the device use its own memory without asking the host. One patent describes a bias bit per page of about 4 KB. Back-invalidation (BISnp/BIRsp) lets a device's inclusive snoop filter invalidate host copies | [snippet]; check the specification before citing |
| Bloom filters in CPU-GPU or accelerator coherence | None found. Search: "Bloom filter coherence CPU GPU heterogeneous accelerator snoop filter region" | search |

## Ranked ideas (both parts)

"Benefit" is my guess at the counter change on the existing small traces, with
the headline traces in brackets. Effort is for the C++ model; RTL is extra.

| # | Idea | Closest prior work | Novel here? | Expected benefit | Effort | Confidence |
|---|---|---|---|---|---|---|
| 1 | **Owner bypass**: an exact per-agent table of the dual regions that agent owns; owner misses skip the directory | HSC region buffer; CGCT; RegionScout NSRT; CXL device bias | Plausibly, as a combination (MGD §7 calls it future work) | Lookups and directory messages fall by the owner-hit share: up to 75% of private-stream misses at R = 4 [94% at R = 16]. Probably 20-60% on `bulk_shared-interleave0` and `llm_decode`, near 0 on `handoff`, `gemm` and `flag_queue`, where regions are shared. A few more empty probes at splits | 1-1.5 days; RTL +4-5 (IMPROVEMENTS item 15) | Medium on direction, low on size |
| 2 | **Sectored region entries** (from sector caches): each region-mode entry gains, per line, A sharer bits and an M bit, R×(A+1) bits in all. Probes and permissions become per line | Sector caches; segment directories (MGD ref. [9]); TR-1798's region-plus-block entries | No (it is a sector directory) | Region mode loses its false invalidations: `bulk_shared` 2,490 → 0, lookups 6,046 → about 4,640 [csv baseline]. Costs 12 bits per entry at the small size (29 → 41) and 96 at the headline size, close to line-mode storage. It is the natural equal-bit baseline: it tests whether dual's gain comes from sharing a tag across a region or from private regions. A sharer bitmap without the per-line M bit only stops probes to agents that hold nothing; it does not remove false invalidations, because region M would still revoke every line | about 1 day; RTL +2 | High |
| 3 | **Hidden-sharer counting filter**: evicted S line entries are hidden instead of back-invalidated | Flask, Rainbow, Stash | No | `read_shared` half dual: lookups 778 → about 120-160, split-replacement invalidations 694 → about 0. At most 1% elsewhere. A split sweep may do the same, and at equal bits extra line entries beat a properly sized filter | 1.5-2 days; RTL +3-4 | High on `read_shared`, high that it is otherwise negligible |
| 4 | Producer-consumer or migratory adaptation: the last writer pushes data, or a predicted reader gets M | Cox, Fowler; Stenström et al. (ISCA 1993); Cheng et al. (HPCA 2007) | No | `flag_queue`: about 2,175 downgrades. Mostly a latency gain, and counts change by tens of percent at most | 1-2 days | Low |
| 5 | **Sharing-history filter**: a 1-hash Bloom filter of region numbers that have split, for example 256 bits charged to the budget and cleared every N splits. It sets dual's allocation granularity and bypass eligibility | Coherence predictors (Mukherjee, Hill, ISCA 1998); an adaptive-granularity patent (US 10,691,602) [snippet]; SS-DGD | No | Safe by construction: it only chooses between two legal paths, so an error costs performance, never correctness. With a fixed split it moves the pressure but does not remove it: region evictions and presence transfers fall, lookups stay flat. Useful as a gate for idea 1 (fewer revocations) and for an MGD shared pool | 0.5-1 day | Medium |
| 6 | **Would not help here:** dead-block replacement; Cuckoo or ZCache tables; sharer-vector compression; ATS or page-bit private marking; SMS footprints, ML predictors, transactional memory, write-combining | Dead-block predictors; Ferdman (HPCA 2011); SCD; SPACE; Cuesta (ISCA 2011); SAHC (MEMSYS 2016) | No | Each one is near 0 on these counters. Directory victims are already dead (`sparse_gather` above), and in `read_shared` none is dead. The tables are fully associative, so there are no conflicts to remove. A is 2-5 bits of a 23-31-bit entry, so there is little to compress. Page marking repeats idea 1 but needs an OS model. The rest change cache misses or concurrency, not directory counters | — | High |

## Design notes

### Owner bypass (idea 1)

**Background: standard vs. simplification.** HSC's region buffer is standard. It is a small per-cache table of
regions for which the cache already holds permission, so a miss on such a region
goes straight to memory. The project skipped it (`IMPROVEMENTS.md:33`) and says it does not
bypass (`protocol.md:252-254`). Dual mode already knows, per region, that one agent
owns it and no one else touches its untracked lines (`protocol.md:364-369`).

**What it stores.** Per agent, a table of region tags with a valid bit, for example 16-64 entries. An entry
means "the directory has a region entry owned by me, and has not revoked it".
It must be exact: a false positive would fetch a line from memory with M
permission while another agent holds a line entry for it, which violates
single-writer.

**Rules.**
1. **Grant.** When the directory allocates a region entry (the "Neither" case), or serves an owner hit (case 2), the GrantM carries a "region granted" bit, and the cache installs the tag.
2. **Bypass.** An owner miss on a granted region reads memory directly and installs M.
   - The directory does not see this miss, so the presence bits become a lower bound. Mark the entry "bypassed", or keep presence exact with a posted notification. The posted notification keeps the lookup count but takes the directory off the critical path.
   - A bypassed entry is **never freed when its presence bits empty** (today it would be, `protocol.md:398, 403-405`). Otherwise another agent's miss would take the "Neither" path and get GrantM while the owner still holds a bypassed M line: two writers.
   - The entry leaves only by eviction, which sweeps it.
   - The "bypassed" bit stays set until then, even after a revocation.
   - The owner's PutS or PutM for a line of a bypassed region whose presence bit is clear is accepted: write any data and acknowledge. Today such a release is an error (`:406`).
3. **Revoke.** A split, or a region-entry eviction, revokes the grant first: the probe to the owner carries a revoke bit, and the owner drops the tag before its ProbeDone.
   - On a split of a bypassed region, the directory must always probe the owner for the target line. The probe may be empty.
   - On eviction of a bypassed region, the directory must ProbeI every line of the region that has no line entry. That is R LINE-scope probes, or one REGION probe with an exclusion mask.
4. **Correctness.** With one operation at a time, a revocation always arrives before a conflicting grant. With concurrency, an in-flight bypass read racing a split is the race HSC handles. Note this as future work.

**Cost in bits.** The agent-side table is outside the directory budget, as in HSC. Report it separately: at the small size, 16 entries × 25 bits = 400 bits per agent. Also run one variant that charges it to the budget. Dual's equal-bit selection then works unchanged.

**Counters it changes.**
- Down: `directory_demand_lookups` and the GetS/GetM, Grant, Commit and CommitAck messages for bypassed misses.
- Up: `empty_probe_targets`, from always-probe splits and region-eviction sweeps.
- Unchanged: cache misses and memory reads.

**Evidence that would confirm it.** Synthesis experiment 4's "bypass-eligible" counter gives the upper bound before anything is built. Count owner hits on a region entry in dual mode. If they are under about 10% of lookups on the headline traces, drop the idea. Then run `latency_estimate.py` with a directory-hop coefficient to show the latency gain.

**Novelty claim, if it holds.** "DgD's private-region entry doubles as an HSC-style bypass permission, so the region buffer needs no separate region directory state. Splits act as revocations." Cite HSC §4.3, MGD §3.3 and §7, and CXL device bias as the page-grain, software-flipped analogue.

### Hidden-sharer counting filter (idea 3)

**What it stores.** m counters of c bits, indexed by a hash of the line address. A counter's value is the number of hidden copies in its bucket.

**On eviction of a line entry:**
- If the entry is M, first send ProbeS: write back dirty data and downgrade the owner to S.
- Then add popcount(mask) to the line's counter and send no ProbeI.
- Only clean S copies are ever hidden, so memory is always current for them.

**Safety: who checks the filter and what they do.**

| Request or event | Filter check | Action |
|---|---|---|
| GetM or Upgrade | Line's counter is above 0 | Send ProbeI to every other agent (a broadcast) before granting |
| GetS that would get the exclusive grant | Line's counter is above 0 | Grant S instead |
| Dual-mode miss with no line entry (case 2 or "Neither") | Line's counter is above 0 | Take the line-table path: allocate a line entry with unknown extra sharers. Region entries have no S state, so without this the region path would grant M beside a hidden S copy |
| PutS, or a probe response, from an agent the entry does not name | — | That agent's copy was a hidden one, so decrement the counter |
| PutS that finds no entry | — | Decrement the counter. This replaces the current "release that matches neither is an error" rule (`protocol.md:403-406`) |

- An Upgrade from a hidden sharer is handled as a GetM. Today the model throws an error for it (`model/src/coherence_model.cc:540`).
- **False positives.** A false positive costs empty probes and a lost E grant. It never costs correctness, because a positive only adds work.
- **False negatives are impossible.** A counter is decremented only when a hidden copy's removal is confirmed.
- **Counters leak upward.** A requester can re-register its own hidden copy. Under `upgrade_grant: data`, the mode-compare setting, a GetM does not say whether the requester holds S, so that copy is never decremented.
  - This is safe, but the counters only ratchet up.
  - Fix: add a 1-bit "I hold S" flag to GetM.
- **Silent clean evictions break this.** Nothing confirms a silent eviction, so counters only grow. Use one of these fixes:
  - allow the filter only with `notify`;
  - add one "hidden" bit per cache line, so that hidden lines always notify;
  - avoid saturation by invalidating, as Flask does.
- **The invariant to change** (`protocol.md:477`, and dual's exact registration at `:373-377`): every cached copy is covered by an entry's mask, or counted in its bucket.
- At A = 2 a broadcast is one probe, the same as a precise entry would send. So the objection in `IMPROVEMENTS.md:29` ("needs a broadcast fallback") mostly disappears for the 2-agent study. At the headline's five agents a broadcast is four probes.

**Bits.** Count the filter in `tracking_bits`.
- Small size: 64 × 4 = 256 bits, about 8 line entries at 31 bits each (`metrics.md:257-271`). Dual's half budget becomes L = 24 and E = 33.
- Headline size: 4,096 × 4 = 16 Kbit, about 712 line entries at 23 bits, or 2.2% of a 32,768-entry table.
- **False-positive rate (one hash, my arithmetic).**
  - Small size: about 24 hidden lines over 64 buckets leaves 31% of buckets nonzero.
  - Headline size: about 4,300 hidden lines × 5 copies over 4,096 buckets leaves 65% nonzero, with about 9% of buckets holding three or more lines (15 or more counts), so 4-bit counters overflow.
  - Saturation therefore needs Flask's fallback: invalidate everything mapped to that bucket.
  - So this filter is deliberately undersized. Most lookups that hit a bucket are false positives, which costs probes but is cheap at A = 2.

**Expected effect.**
- `read_shared` half dual: lookups 778 → about 120-160 (guess). The extra lookups come from withheld E grants that later need an Upgrade. ProbeI messages 704 → tens; `empty_probe_targets` 0 → tens.
- Everything else: at most 1%.
- At the headline size the same thrash should appear: 12,288 lines shared by all five agents against a half-budget dual line table of about 8,000 entries (guess).
- **Confirming test.** Run `read_shared` at 0.5× and 0.25× budgets, in line and dual mode, with and without the filter. Lookups should return to the full-budget value.
- **Decisive control.** Compare against the best dual split from the sweep. If a split recovers 120, report the filter as "not needed when the split adapts", which agrees with MGD §5.6.

## What to hold equal

- Charge every directory-side filter bit to `tracking_bits`. Extend `metrics.md:266-272` with a `filter` term, and select tables by whole sets as now.
- Report agent-side tables (idea 1) separately, plus one run that charges them.
- Keep the cache geometry fixed, and report `empty_probe_targets` and probe messages next to lookups. Filters trade lookups and invalidations for probes.
- Run `notify` and `silent` columns. Idea 3 needs a stated rule for `silent`.
- DPI lockstep: either implement the change in the RTL, or exclude the new counters and the mode from `make rtl-test`.

## Sources used

- Repository [read]: `docs/protocol.md`, `IMPROVEMENTS.md`, `docs/metrics.md`, `model/src/coherence_model.cc`, `results/mode-compare/summary.md` and `raw.csv`, `workloads/generators/README.md`.
- MGD (`mgd.txt` [read]: §3.3, §6, §7, the SCT discussion).
- Flask: https://www.ce.unican.es/pdf/Flask-HPCA-2015.pdf [read].
- Rainbow: https://arxiv.org/pdf/2002.03944 [read].
- Tagless: https://dblp.dagstuhl.de/rec/conf/micro/ZebchukSQM09.html [snippet].
- DIR1-SISD (Davari, PACT 2015), whose search summary described Stash: https://webs.um.es/aros/papers/pdfs/mdavari-pact15.pdf [snippet].
- CXL bias and back-invalidation: https://www.synopsys.com/blogs/chip-design/introduction-cxl-device-types.html and https://lpc.events/event/19/contributions/2062/attachments/1810/3891/lpc25-dbueso-cxl-backinvalidate.pdf [snippet].
- Arm snoop-filter patents: https://patents.google.com/patent/US9990292 [snippet].
- Adaptive granularity patent: https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/10691602 [snippet].
