# Critic B: holes in what was done

Scope: the work as it stands on 2026-11-15 (the 324-run `mode-compare`, the
protocol, the docs). Repository files were read, not run. I read MGD (Zebchuk,
Falsafi, Moshovos, MICRO 2013) and HSC (Power et al., MICRO 2013) in full text,
using local copies in `scratchpad/novelty/papers/`. Cantin et al. (ISCA 2005),
Spandex (ISCA 2018) and the CXL arXiv paper (2502.11046) I read at abstract level
only. Statements about AMBA CHI and CXL.cache are from memory and are marked
"(recall)". Counts quoted without a source come from my own pass over
`results/mode-compare/raw.csv` (seed 1, `exclusive` grant unless stated).

## (a) Verdict

What exists is a well-verified functional model and RTL of an MGD-style dual-grain
directory. The one experiment, though, cannot show any granularity benefit: region
mode was built without HSC's bypass, dual mode differs from MGD by having a split
table and no merging, and the traces almost never exercise coherence while data is
resident. As a result, every finding is either expected from the design, already
shown in MGD, HSC or Cantin, or an artifact of the project's own departures from
those papers. At equal storage, no mode beats line mode by more than 1.7% on any
workload, so the current evidence says "line mode is as good or better". It does
not say "dual gets some of both".

## (b) Ranked holes

### Invalidates a conclusion

**H1. Region mode keeps the cost of coarse tracking and none of its mechanism.**
- `docs/protocol.md:252-254` says: "This version does not bypass directory requests
  using a private region-permission table." Every miss goes to the directory
  (`protocol.md:229`, row "M, a").
- In HSC, the whole benefit is that L2 misses to a region already held go "directly
  to memory without any directory involvement" (§4.1). HSC reports 94% less
  directory bandwidth and more than 2x speedup (abstract, §4.2). Cantin's region
  coherence array exists to avoid broadcasts (55-97% of the unnecessary ones are
  removed, per the abstract).
- So the comparison's main metric, demand lookups, can only tie or get worse for
  region mode. Region's one small "win" (llm_decode, 124.1 vs 125) comes from
  promoting sibling lines, which is an E-like effect.
- The skip is recorded as a known difference (`IMPROVEMENTS.md:33`, item 15). The
  results never state its consequence: findings 3 and 5 compare region mode's
  costs against a version of region mode that has none of its benefits.
- **Fix:** add HSC-style permission at the cache for private regions, where a hit
  skips the directory, and count lookups that were avoided. Or drop "lookups" as the
  region-versus-line metric and say that region mode here is a storage-only design.

**H2. Finding 4's numbers come from the project's departures from MGD, not from
dual-grain tracking.**
- MGD keeps block and region entries in one set-associative structure
  (§3.2). §5.6, "Importance of Common Storage", says separate structures
  "would require over 50% more regions". MGD also merges a block entry back into
  the region when that entry is evicted (§3.3).
- The project uses two tables split 50/50 by bits (`scripts/compare_modes.py:190-192`)
  and no merging (0005 "Merging" row; `protocol.md:408-409`).
- `read_shared` half: dual's 32-entry line table cannot hold the 48 shared lines, so
  lookups are 778 vs 120. Its region table peaks at 12 of 33 live entries. A shared
  pool, as in MGD, would hold about 64 line-equivalents and would not thrash.
- `flag_queue` full: 1,473 line-table evictions with only 11 of 66 region entries
  live.
- The "6.5x", "268 evictions" and "45 at full budget" figures
  (`results/README.md:62-65`) therefore show the partition, not the idea. This
  repeats MGD §5.6 in the negative.
- The wording "with 64 line entries instead of 128" (`results/README.md:61`)
  suggests a saving. The bits are equal (3,964 vs 3,968), so it is not one.
- **Fix:** the dual-split sweep (`IMPROVEMENTS.md:61`, item 28) at minimum.
  Better, the shared table (item 16, skipped at `IMPROVEMENTS.md:34`) plus MGD's
  merge-on-evict.

### Weakens a conclusion

**H3. The workloads hardly exercise coherence or directory capacity.**
- Demand lookups equal memory reads, and equal data plus permission misses, in all
  324 rows. The headline metric is just the private-cache miss count.
- With 64-line caches (`configs/workloads/workloads-small.yml:9-10`), footprints
  are 4 to 32 times the cache (`summary.md:9,28,104`). Most misses are therefore
  capacity misses, and those are the same in every mode.
- Coherence invalidations, line mode:
  - `handoff`: 0 of 5,120 lookups. All 4,992 invalidations are cache
    replacements, and only the last 64 lines of each handoff are still resident.
  - `gemm`: 16 of 2,528.
  - `llm_decode`: 60 of 6,240.
  - `sparse_gather`: 242 of 10,584.
- So finding 5, "barely separate", follows from the trace sizes. The README's
  explanation, "whole regions change hands together" (`results/README.md:67-68`),
  is not what the counters show: the data was evicted before the handoff.
- The directory evictions at half budget are also nearly free. In `bulk_shared`
  line half, 4,388 directory-replacement invalidations replace 4,213
  cache-replacement ones, and lookups go from 4,637 to 4,642. The README admits
  this for finding 2.
- That means the experiment cannot reward coverage. MGD's methodology is to shrink
  the directory until miss rate rises (§5.3, L2/L3 MPKI against Sparse0.5×). Here
  even line mode at 0.5× shows no rise, so no mode can be ranked on storage.
- **Fix:** workloads whose private working set is reused, fits the caches, and
  exceeds line-mode directory reach. Report a curve of storage against
  coherence-induced misses, split out by cause.

**H4. The runs use the pre-realism settings that 0007 itself says favor line mode.**
- The base config is fully associative with round-robin replacement, `memory`,
  `data`, `notify`, two equal 64-line caches, and R = 4
  (`workloads-small.yml:6-20`; experiment file line 3).
- 0007 says: "Fully associative tables are also the best case for line mode, so the
  current results favor it" (`0007:25`). Its headline setup (row 14: 4+1 agents,
  16-line regions, set-associative tables, `tree_plru`, `forward`, `permission`)
  is "pending" (`0007:8`).
- With R = 4 (256 B), region entries are far smaller than MGD's 1 KB regions
  (§5.1) and HSC's (Fig. 3). That shrinks both the coverage gain and the
  false-sharing exposure.
- **Fix:** run the row-14 experiment before writing any conclusion. Conflict misses
  in a set-associative line table are the main way region and dual can win.

**H5. "CPU-accelerator" is only a label, and serialization removes the effects
that HSC measures.**
- A role sets only cache size (`protocol.md:41-43`), and the sizes are equal here.
  Every agent runs the same MSI write-back protocol.
- HSC models write-through VI GPU caches, 2 CPU cores plus 32 CUs, and 700 GB/s,
  in timing simulation (§5.1, Table 1). Its motivation is MSHR and directory
  congestion: "tens of thousands of MSHR entries" (§1). A one-operation-at-a-time
  model cannot show any of this.
- In fairness, HSC's region directory keeps "one bit for each cluster" (§4.4), so
  two directory agents is closer to HSC than it looks. The weakness is the lack of
  concurrency and timing, not the agent count.
- The missing realistic effects:
  - region-scope blocking while lines are in flight;
  - split races (MGD §3.4 needs insertion-queue reservation; SCT's races caused up
    to 16% slowdown, MGD §1);
  - the latency of region and per-line ProbeI sequences.
- Every one of those cuts against coarse tracking, so serialization flatters
  region and dual on exactly the dimension the proposal lists (latency).
- **Fix:** state that the results are functional only. Run
  `scripts/latency_estimate.py` with its coefficient sweep over the saved runs. Its
  coefficients are all assumptions (`configs/experiments/latency-coefficients.yml:3-6`),
  so present the result as a ratio between modes, not as a latency.

**H6. The software baseline is absent, and the trace suite cannot ask the
proposal's question.**
- `modes: [line, region, dual]` (experiment file line 15), so there is no software
  column.
- Every generated trace is built to satisfy the handoff rules software needs
  (`workloads/generators/README.md`, "Generation fails if a trace would break
  either handoff rule"). Software mode's handoffs are also range-exact, which is
  its best case (`IMPROVEMENTS.md:85`).
- So no workload in the suite needs hardware coherence by construction. "Which
  workloads benefit most from hardware-managed coherence?" (`docs/proposal.md:8`)
  cannot come out as anything but "none needs it". The answer would then turn
  entirely on the made-up coefficients.
- The realistic alternatives for accelerators are not modeled:
  - GPU-style self-invalidation and write-through, as in Spandex and HSC's VI GPU
    caches (abstract level for Spandex, read in full for HSC);
  - CXL.cache device-bias flipping at page granularity (recall).
- **Fix:** add workloads with fine-grained, data-dependent sharing (for example
  `random`, or atomics or flag polling) where software must over-flush. Charge
  software for flushes over a whole range or a whole cache, not exact lines.

**H7. Finding 1 is correct, but it is a check on the method, not a result.**
- The numbers are right: line drops from 135 to 69, and with `exclusive` line and
  dual are 69 vs 69.
- It shows that the earlier advantage was the E state, as 0006 predicted
  (`0006:17,36`).
- Real directories grant E, so the `shared` column does not model a realistic
  baseline. It belongs in an appendix.

**H8. Statistics: the seeds are not replicates, and the absolute counts are tiny.**
- For `handoff`, `gemm`, `llm_decode` and `flag_queue`, the seed changes only
  written values. The generators README says so, and the min-max spread of lookups
  is 0.000.
- "Median over seeds 1-3" is therefore one sample for half the suite. The planned
  20-30 seeds (`IMPROVEMENTS.md:62`) would add nothing there.
- `read_shared`'s "30% more lookups" is 146 vs 120 lookups in a 6,540-record
  trace.
- MGD used SMARTS sampling over billions of instructions on 16 commercial and
  PARSEC workloads (§5.1).
- **Fix:** seeds that change addresses and interleaving, report absolute counts
  beside percentages, and use longer traces.

**H9. The equal-bit budget is defined in a way that overprovisions region mode.**
- "Full" is line mode at L = 2 × 64, exactly 1× the cached lines
  (`mode-compare.yml:17-21`).
- Region entries cost 29 bits against a line entry's 31 (`docs/metrics.md:287`), so
  region mode gets 136 entries. It never needs more than about 33 live entries
  (128 lines / 4, plus 1), except in `sparse_gather` (peak 102).
- Finding 2, "covers about four times the memory", is therefore R = 4 arithmetic
  and adds nothing beyond MGD, HSC and Cantin.
- Replacement bits are excluded (0007 row 10), and dual's second table search
  costs energy that the bit count does not include.
- **Fix:** report storage at iso-performance, MGD-style, not performance at
  iso-bits with a budget no mode fills.

### Cosmetic or claims

- **H10.** `README.md:13-17` says the project compares four configurations
  "measuring storage, false invalidations, latency, and flushes". The results have
  three modes and no latency or flush numbers.
- **H11.** `results/README.md:73-74` says "there are no traffic bytes". `raw.csv`
  has 400 traffic columns. Either use them or say they are unreported.
- **H12.** "Dual mode has no false invalidations" (`results/README.md:59`) holds
  by definition: every dual probe is LINE scope, and 0005's Metrics row says the
  counter is "always 0". Calling it a finding overclaims.
- **H13.** "Evicted up to 66 entries" (`results/README.md:48`) is a rate per 1,000
  records, not an entry count.
- **H14.** `run-details.json:14` records `"modified": true`, so the committed
  results come from a dirty worktree. Both hand-checked runs are line mode
  (`results/README.md:34-37`), so neither region nor dual counts were checked by
  hand.
- **H15.** Protocol realism gaps that would shift the numbers:
  - MSI without O: GetS on dirty data always writes memory (`protocol.md:276-277`).
  - Region mode has no E-like region grant beyond sibling promotion.
  - Every grant for an S line carries data in these runs (`data`), which inflates
    region mode's permission misses: 1,402 of its 6,046 lookups in `bulk_shared`.
  - CHI's UC/UD/SC/SD states with DCT and DMT, and CXL.cache's inclusive host
    snoop filter with back-invalidation (recall), would change how costly
    collateral downgrades and directory evictions are.

## (c) Which of the five findings survive

| # | Finding | Status |
|---|---|---|
| 1 | The exclusive grant matters only for read-then-write | **Survives** as a methodology check. It is a known MESI effect, not a contribution |
| 2 | Region mode covers 4x at equal storage | **Arithmetically true and trivial** (R = 4, entries cost about the same). The fact that coverage buys nothing here is the interesting part, and it is an artifact of trace size (H3) |
| 3 | Region mode pays for false sharing | **Survives qualitatively**, but it is constructed. `interleave_lines` puts both agents in every region (`summary.md:28`, 256 of 260 regions without a shared line), and region mode has no benefit to offset the cost (H1). This is already known from Cantin, MGD and HSC |
| 4 | Dual has no false invalidations, but its line table thrashes | First half true **by definition**. Second half **does not survive** as a claim about dual-grain tracking; it is a claim about the fixed split without merging (H2) |
| 5 | handoff, gemm and llm_decode barely separate the modes | **The numbers survive; the explanation does not.** The modes barely separate because coherence events are 0-1% of misses with 64-line caches (H3) |

A reviewer would learn nothing here that is not already in MGD §5.3-5.6 or HSC §4.

## (d) The cheapest changes that would most raise the value

1. **Run the row-14 headline experiment.** It is already built: set-associative
   tables, 16-line regions, `forward` and `permission`. Add the dual-split sweep
   (25/50/75%). Roughly a day, and it removes H4 and most of H2.
2. **Report misses by cause.** Split coherence-induced misses (false invalidation,
   directory or split replacement, upgrade) from cold and capacity misses, using
   counters that exist today. Use that, not raw lookups, as the headline. A few
   hours of scripting, and it makes H3 visible and honest.
3. **Do one storage sweep MGD-style.** Shrink each mode's budget (2×, 1×, 0.5×,
   0.25×, 0.125×) on traces that reuse a private working set. The question is how
   small a directory can get before coherence-induced misses rise by more than X%.
   This is the only test that can show dual's claimed benefit.
4. **Add a minimal region-permission bypass in the model.** One "region private
   at cache" bit that lets owner misses skip the lookup, counted as lookups
   avoided. Without it, region and dual can never win on lookups or traffic. If it
   is too costly, reword region mode as "storage-only coarse tracking" everywhere.
5. **Add the software column**, plus one workload where exact handoffs are not
   possible (fine-grained flags or `random`), and the latency-estimate ratio with
   its sweep. This answers the proposal's first question, or states clearly that it
   cannot be answered.
6. **Fix the claims.** Rewrite README lines 13-17, finding 2's units, finding 4's
   "instead of 128", the traffic-bytes sentence, and finding 5's explanation.
   Re-run from a clean tree. Under an hour.

Sources: MGD full text (Infoscience EPFL, multigrain_micro13.pdf), §3.2-3.4, §5.1,
§5.3, §5.6. HSC full text (arch.cs.ucdavis.edu/assets/papers/micro13-hsc.pdf),
abstract, §1, §4.1-4.5, §5.1, Table 1. Cantin et al., ISCA 2005, abstract only.
Spandex, ISCA 2018, and arXiv 2502.11046, abstract only.
