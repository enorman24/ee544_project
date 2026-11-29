# Synthesis: novelty review of the dual-granularity directory project

The verification labels used below are:

- **[read]**: I read the primary text myself in this session.
- **[csv]**: I computed the figure from `results/mode-compare/raw.csv`.
- **[report]**: taken from a reviewer's report and not re-checked.
- **[snippet]**: search-result or abstract level only.
- **[recalled]** and **[via X]**: from memory, or seen only through paper X.

## Verdicts

**(a) Is the mechanism novel? No. The prior-work critic wins.**

- Request by request, dual mode is the Dual-grain Directory (DgD) from Zebchuk, Falsafi and Moshovos, *Multi-Grain Coherence Directories*, MICRO 2013. The overlap covers:
  - the entry format (§3.1);
  - parallel lookup, which §3.2.1 describes, with footnote 2 in §3.3 explaining why searching the region first is invalid;
  - per-block back-invalidation (§3.2.3);
  - the one-line split and the region entry that persists after it (§3.3);
  - all four lookup cases (§3.4).
- The project departs from DgD in three places, and all three are simplifications:
  - two fixed tables instead of one skewed pool;
  - no merge;
  - round-robin or tree-PLRU replacement instead of Zcache-style replacement.
- Region mode is HSC's region directory without the region buffer that produces HSC's benefit (Power et al., MICRO 2013, §4.1, §4.3).
- The project already admits the mechanism's origin (`docs/protocol.md:18-20`, `docs/decisions/0005-dual-mode-acceptance.md:24-28`). Its framing questions do not, and they need fixing (below).

**(b) Is the project distinct, and worth its claims? Distinct: yes, narrowly. Worth its current claims: no.**

- **What is distinct.** One framework compares a line directory, an HSC-style region directory, a simplified DgD and a software-handoff baseline on CPU-accelerator sharing patterns, at equal tracking bits, with every invalidation attributed to its cause. The RTL is checked against the model after every record.
  - I found no study that does this. Each pairwise comparison exists: DgD against sparse directories (MGD), region against block directories (HSC), coherent against non-coherent accelerators (Giri et al., NOCS 2018), and hybrid against hardware coherence (Cohesion; SAHC).
  - So the defender is right about what is distinct.
- **What the evidence shows.** The holes critic is right about what the current results can claim. With the realistic exclusive grant, no mode beats line mode by more than 3.2% on lookups, total invalidations, writebacks or traffic bytes at either budget [csv]. Demand lookups equal private-cache misses in all 324 rows [csv].
- **The defensible contribution today** is a verified, equal-storage, cause-attributed re-evaluation framework, plus one methodological result: the exclusive-grant confound. "Dual gets some of both" is not yet supported.

## Verification table

| # | Claim | Mark | Evidence |
|---|---|---|---|
| 1 | Dual mode is DgD "rule for rule" | **Confirmed** for transitions; **corrected** for structure | [read] MGD §3.1 (owner and present vector), §3.2.1, §3.3 fn. 2, §3.2.3, §3.3, §3.4 cases 1-4(ii), against `0005:35-40` and `protocol.md:379-409`. The departures: one skewed pool where "any entry can track either a block or region" (§3.2) against two tables (`0005:34`); merge when evicting a block entry with a single sharer that owns the region (§3.3) against none (`0005:41`); Zcache-style breadth-first replacement and an insertion queue (§3.2.2, §3.4.2) against per-table pointers. The E-like GrantM matches MGD's MESI baseline (§5.1, "MESI coherence protocol"). That DgD's owner gets E is my inference |
| 2 | MGD §5.6: separate structures "would require over 50% more regions" | **Confirmed** | [read] §5.6, "Importance of Common Storage" |
| 3 | Region mode = HSC region directory minus the region buffer | **Confirmed** | [read] HSC §4.1, Fig. 3a: tag, 2-bit state, one bit per cluster, and "the entire region is marked as shared". §4.1/§4.3: misses with region permission go "directly to memory without any directory involvement". Project: `protocol.md:252-254`, `IMPROVEMENTS.md:33` |
| 4 | HSC itself names the gap | **Confirmed** | [read] HSC related work: Basu et al.'s dual-grain design is for CMPs; HSC "aims to reduce the bandwidth to the directory, not the directory size" |
| 5 | SAHC covers the same question for CPU-GPU systems | **Corrected** | [read] SAHC abstract, §1, §6.2: same setting and the same coarse-then-fine intuition (page-grain permissions via the virtual-memory hardware, falling back to block-grain for frequently shared pages). But the coarse side is managed by the OS. SAHC measures lookups saved and runtime, not directory storage, and compares only ideal, baseline block directory, SAHC-T and SAHC-A. It has no region-only or dual configuration |
| 6 | TR-1798 asks the same question | **Corrected** | [read] abstract, §1, §5.1. It asks the same storage-against-unnecessary-probes question, on a 16-core CMP. Its baselines are FullBit, CoarseGrained (a 4-bit grouped-*core* vector, not regions) and SingleID, so it has no region-only directory and no accelerator. Storage differs across designs, so the comparison is not iso-bit |
| 7 | "No mode beats line by more than 1.7% at equal storage" | **Corrected (scoped)** | [csv] Holds only for lookups under `exclusive`: the best is gemm half, dual 2,485 vs 2,528. Under `exclusive`, the best gain on each other counter is: total invalidations 3.2% (gemm half dual); writebacks 2.8% and logical bytes 2.7% (bulk_shared-interleave0 half dual). Under `shared`, dual beats line by 48.6% (interleave0 half, 4,678 vs 9,094), which is the E-state effect of finding 1. Coherence invalidations alone, flag_queue half: dual 1 vs line 64 |
| 8 | Lookups equal misses in all 324 rows | **Confirmed** | [csv] Lookups also equal `memory_line_reads` in all 324 rows |
| 9 | handoff has 0 coherence invalidations | **Confirmed, with a nuance** | [csv] Line, full budget: 0 coherence invalidations and 4,992 cache-replacement invalidations out of 5,120 lookups. It does have 1,024 downgrades, the same in every mode at the full budget (line half: 512). The handoffs exercise coherence, but identically across modes |
| 10 | read_shared half: 778 vs 120 | **Confirmed** (seed 1; median 777) | [csv] Equals 119 vs 18 per 1,000 records (`results/README.md:63`). Line table 32 entries, 352 line-directory evictions; region-table peak 12 of 33. Critic B's region figure of 146 is seed 1; the median is 156 |
| 11 | Seed spread 0 | **Confirmed for 5 of 9 workloads** | [csv] handoff, gemm, llm_decode, flag_queue and flag_queue-separate. Lookup spreads elsewhere: bulk_shared 101, interleave0 54, sparse_gather 20, read_shared 10 |
| 12 | Split fixed at 50/50; no headline possible | **Confirmed** | [read] `scripts/compare_modes.py:190-192` (`budget // 2`); `:207` rejects anything but 2 agents with equal caches (`docs/tasks.md:382-385`) |
| 13 | Traffic exists but "no traffic bytes"; dirty worktree | **Confirmed** | [csv] 400 traffic columns, 300 of them byte counts, against `results/README.md:73-74`. `run-details.json:14` has `"modified": true` |
| 14 | No granularity paper has a software column (defender) | **Corrected** | [read] Giri, Mantovani, Carloni, NOCS 2018, §I: compares non-coherent DMA, LLC-coherent and fully coherent accelerators. Cohesion [report] and SAHC [read] compare hybrids against hardware coherence. None varies directory granularity, so the *combination* is what is new |
| 15 | MGD title | **Confirmed**: plural | [read] The PDF's first line reads "Multi-Grain Coherence Directories"; `docs/proposal.md:11` has the singular |
| 16 | An equal-bit line/region/dual (and software) comparison on CPU-accelerator traces exists | **Unverified: not found** | Searched: "dual-grain coherence directory CPU GPU accelerator region directory comparison storage"; "region coherence versus block directory versus software coherence heterogeneous accelerator equal storage evaluation"; "multi-grain directory heterogeneous SoC accelerator snoop filter coarse-grained tracking"; "dual-grain directory GPU OR accelerator coherence 2020-2025". Hits: MGD, HSC, TR-1798, CGCT, SCT, SS-DGD (J. Supercomputing, year unverified), Hechtman and Sorin arXiv:1310.7792 (CPU-GPU hardware coherence, no granularity; abstract read), and patents [snippet]. Forward citations were not exhaustively checked, so write "to our knowledge" |

## Recommendations

### 1. Contribution statement (replace the "we ask whether" framing)

> Dual-grain directories (SCT, MICRO 2012; MGD, MICRO 2013; Basu et al., TR-1798) were proposed and evaluated for CPU multicores. Region coherence (HSC, MICRO 2013) and software-assisted or hybrid coherence (Cohesion, ISCA 2010; SAHC, MEMSYS 2016) were proposed for CPU-GPU and accelerator systems, but each was compared against line-grain hardware coherence, an ideal, broadcast or pure software coherence, never against the other coarse or dual-grain designs. We re-evaluate these choices side by side for CPU-accelerator sharing patterns: a line-grain sparse directory, an HSC-style region directory (without HSC's region buffer, which isolates the effect of directory granularity), a simplified DgD (two fixed tables, no merging), and a software-handoff baseline, all at equal tracking-bit budgets. Every invalidation, downgrade and writeback is attributed to its cause, and all three hardware directories exist as RTL checked against the comparison model after every trace record. Two results so far: comparisons between granularity schemes must control for the exclusive-read state, which by itself produced an apparent 25% dual-mode advantage; and [headline result to be filled in from experiments 1-3].

Fill in the last clause only from the experiments below. Do not reuse the defender's "4x reach nearly free", "barely separate" or "collapses when shared" clauses. Rows 7, 9 and 10 show that these come from small traces and the fixed split.

### 2. Claim fixes

| File:line | Problem | Fix |
|---|---|---|
| `README.md:11-13`, `docs/proposal.md:4` | Pose as open a question that MGD and TR-1798 answered for CMPs | "We re-evaluate dual-grain tracking (MGD's DgD) against region and line tracking, and software coherence, for CPU-accelerator sharing" |
| `README.md:13-17`, `docs/proposal.md:16` | Claim four configurations and latency/flush metrics | The results so far have three hardware modes, with no latency or flush numbers; say so, or add them |
| `docs/proposal.md:11` | MGD title singular | "Multi-Grain Coherence Directories" (doi 10.1145/2540708.2540739); cite sections per rule |
| `docs/protocol.md:18-20` | Says "adapts the split", nothing more | Add: "simplified: two fixed tables instead of one pool (MGD §3.2, §5.6), no merge (§3.3)" |
| `results/README.md:46-51` (finding 2) | "4x" is the arithmetic of R = 4 and equal entry sizes; "evicted up to 66 entries" is a rate per 1,000 records | State it as arithmetic and fix the units |
| `results/README.md:52-58` (finding 3) | Region's costs shown with none of its benefit | Add: "region mode here has no region buffer (`protocol.md:252-254`), so it cannot save lookups" |
| `results/README.md:59-65` (finding 4) | "64 line entries instead of 128" suggests a saving (bits are equal, 3,964 vs 3,968). "No false invalidations" is true by construction (`0005:43`). The thrashing comes from the fixed split | Reword, and cite MGD §5.6 as predicting it |
| `results/README.md:66-68` (finding 5) | "whole regions change hands together" is not what the counters show | "Coherence actions are a small, mode-independent share of misses. In handoff, 4,992 lines left the caches by replacement, against 5,120 lookups; the 1,024 downgrades are the same in every mode at the full budget" |
| `results/README.md:73-74` | "no traffic bytes" | Traffic byte counters exist (300 columns); report them or say they are unreported |
| `results/README.md:34-37`, `run-details.json:14` | Hand checks cover line mode only; results come from a dirty tree | Re-run from a clean tree; hand-check one region and one dual run |

### 3. Experiments, ranked by value per effort

**0. Report misses by cause** (scripting only, hours).
- Split each miss into cold/capacity, coherence (true sharing), false-sharing invalidation, directory replacement, and split replacement. The existing counters suffice.
- Make coherence-induced misses the headline instead of raw lookups. Otherwise every table reduces to cache capacity misses (row 8).

**1. The row-14 headline with dual-split and region-size sweeps** (about 1-2 days; changes the most).
- Prerequisites: compute the budget as factor × total cached lines and lift the check at `compare_modes.py:207`. Make the split a parameter (`:190-192`) with values 25/50/75%.
- Region sizes: 4, 16 and 64 lines. Include the existing SpMV/BFS real-data kernels.
- This removes the bias that 0007:25 admits (fully associative tables favor line mode).
- If the best split recovers line mode's results on `read_shared` and `sparse_gather`, finding 4 becomes "the fixed split, not dual-grain tracking", which agrees with MGD §5.6 quantitatively. Build MGD's shared pool (IMPROVEMENTS item 16) only if no split recovers them.

**2. An MGD-style storage sweep on a workload whose private working set is reused** (about 1 day).
- The workload: a generator or preset variant where each agent makes repeated passes over a private array that fits its cache but exceeds line-mode directory reach at small budgets, plus a few shared lines.
- Sweep each mode's budget over 2×, 1×, 0.5×, 0.25× and 0.125×. Report the smallest budget whose coherence-induced misses stay within X% of the largest.
- This is MGD's method (§5.3 [read]: how small the directory can get before private-L2 MPKI rises; DgD at 0.25-0.5 entries per private block, §5.2). It is the only test that can show dual's claimed benefit. Today even line mode at 0.5× shows no extra misses, so storage cannot be ranked.

**3. The software column on a workload that needs hardware coherence** (about 1 day).
- Add `software` to `modes`.
- Add one workload with fine-grained, data-dependent sharing (flag polling, or producer-consumer with small, irregular handoffs). In it, realistic software must flush a whole buffer or the whole cache, not exact lines.
- Charge both the range-exact cost (the best case, `IMPROVEMENTS.md:85`) and the whole-buffer cost. Report the latency-estimate *ratio* across a coefficient sweep, because the coefficients are assumptions.
- Without this, `proposal.md:8`'s "which workloads need hardware coherence" comes out as "none" by construction: generators reject any trace that breaks a handoff rule.

**4. A "bypass-eligible lookups" counter** (half a day, model only).
- In region mode, count demand misses where the requester already holds sufficient region permission. In dual mode, count owner misses that hit its own region entry.
- This is an upper bound on HSC's region-buffer saving, obtained without building the buffer. It turns "region mode cannot win on lookups" into a measured bound.
- Keep the counter outside the DPI comparison, or add it to the RTL as well.

### 4. Citations to add

1. Basu, Beckmann, Hill, Reinhardt, TR-1798 (2013) [read].
2. Basu, Puthoor, Che, Beckmann, SAHC, MEMSYS 2016 [read].
3. Alisafaee, SCT, MICRO 2012 [via MGD §4].
4. Kelm et al., Cohesion, ISCA 2010 [report].
5. Giri, Mantovani, Carloni, NOCS 2018 [read §I].
6. Zuckerman et al., Cohmeleon, MICRO 2021 [snippet].
7. Cuesta et al., ISCA 2011 (MGD §6 contrasts it [read]).
8. Moshovos, RegionScout, ISCA 2005 [recalled].

Check the AMD patents (US 8,812,786; US 11,119,926) before citing them [snippet]. The CXL arXiv paper is cacheline-granular, so cite it for motivation only.

### 5. What not to spend time on

- **More seeds for handoff, gemm, llm_decode and flag_queue.** The seed changes only values, so their spread is 0. Make seeds change addresses first.
- **Concurrency and transient states** (item 8), MOESI, the gem5 cross-check, Genus synthesis, GPU traces and UVM. None of these changes either verdict.
- **The `shared` read-grant column** beyond an appendix.
- **The full HSC region buffer** (4-5 days). Counter 4 gives the bound.

### 6. Short notes on what is standard and what is simplified

These notes are general background unless a section is cited.


- **Exclusive grant (E).** Standard in MESI. A reader with no other sharers gets a writable clean copy. A comparison without it credits dual mode with E's benefit, which is finding 1.
- **Inclusive directory with back-invalidation.** Standard for sparse directories (MGD §3.2.3): evicting a directory entry must invalidate the copies it tracks. These are "directory replacement" invalidations.
- **Clean-eviction notify vs. silent.** Both appear in real systems. MGD assumes notifications (§3.4.1); many real systems drop clean lines silently and tolerate stale sharer bits. Silent evictions change dual mode's exact registration, so run them as the second column.
- **Serialized traces.** A simplification. With one operation at a time there are no races, no blocking while a region is in flight, and no MSHR pressure. Each of these costs coarse tracking more than line tracking, so the results are functional counts, not performance.
- **Equal bits vs. equal performance.** The project fixes bits and compares misses. MGD fixes performance and reports how much storage each design saves. The second answers "does dual save area?" directly.
- **MSI without O, and a fixed two-table split.** Both are simplifications; experiment 1 sweeps the split.
