# Realism improvements

Options for making the project more realistic, from two research passes on
2026-11-14 (repo reading plus web search), and items 33–47 from the novelty
review of 2026-11-15 ([direction](docs/plans/2026-11-15-novelty-direction.md)). Elliot picks items by number. The
**Chosen** column marks them, and each chosen item gets its own plan or decision
before it is implemented.

- **Days:** calendar days for Elliot directing Claude Code agents, calibrated
  on past work. 0006, the four new workloads, and the mode comparison took
  about 1 day each.
- **Rec.:** Claude's recommendation.
- **Chosen:** Elliot's picks (2026-11-14). Blank means a skipped
  recommendation or an undecided item.

## Hardware and protocol

| # | Idea | What it makes more realistic | Days | What carries over | Rec. | Chosen |
|---|---|---|---|---|---|---|
| 1 | 4–16 agents, model first | How presence bits and dual mode scale. Two agents is the biggest "toy" sign | ~2 | High: `dgc::agent_count` and `AGENTS` are already a constant and a parameter; generators need rewriting for N agents | Do | Yes |
| 2 | 4 agents in RTL | Probing several sharers in hardware | ~2 | High: `AGENTS` is already on every directory port | Maybe, after 1 | Yes |
| 3 | Different cache sizes per agent | Small CPU caches next to a large accelerator cache | ~0.5–1 | High: one config field becomes per-agent | Do, with 1 | Yes |
| 4 | Set-associative caches and directory (8–16 ways, LRU) | Real conflict evictions. Fully associative is the best case for line mode, so the current results favor it | ~2 model, +2 RTL | Medium: lookup and victim choice in `coherence_model.cc` and `dgc_line_dir.sv` | Do, model first | Yes, model and RTL |
| 5 | Cache-to-cache forwarding | Dirty data goes straight between caches instead of through memory | ~2 | High: already planned as `dirty_transfer` in the protocol | Do | Yes, model and RTL |
| 6 | Upgrades without data (S→M) | Removes a wasted line transfer | ~1 | High: already planned | Do | Yes, model and RTL |
| 7 | Silent clean evictions | Stale sharer bits, which cause real false invalidations | ~1 | High for line and region; dual's exact-registration rule (0005) needs a decision | Maybe | Yes |
| 8 | Transient states, one outstanding request per agent | Races: writeback against probe, invalidation during a fill | ~6–8 with RTL, ~3 model only | Low: model becomes event-driven, both FSMs and the testbench are rewritten, new trace version | Maybe, model only | No |
| 9 | Non-blocking directory with MSHRs | Throughput under many outstanding requests | ~8–10 | Low | Skip | |
| 10 | MOESI Owned state | Avoids the memory writeback when dirty data is shared | ~2 | Needs 5 | Skip: 0006 already covers E | |
| 11 | Non-inclusive directory | Snoop-filter-style tracking | ~2 | Low: breaks the replacement invariant | Revisit as 41, after round 3's counters | |
| 12 | Real RISC-V cores as agents (CVA6, Rocket, Ibex) | Real instruction streams | ~7–10 | Low | Skip: CVA6's L1 is write-through and gets coherence from OpenPiton; 15–16 give real streams cheaper | |
| 13 | CHI/ACE/TileLink mapping table in the docs | Ties the project's messages to industry protocols | ~0.5 | n/a | Do (table only, no RTL wrapper) | No |
| 14 | gem5 Ruby CHI cross-check, one configuration | Checks line-mode traffic against a mature simulator | ~2 | Low: separate code; traces reused | Skip for now (Elliot, 2026-11-14) | |
| 15 | Region buffer in the caches (HSC) | HSC's main bandwidth saving | ~4–5 | Low: new cache state and rules | Revisit as 39 (owner bypass), after 34 measures the bound | |
| 16 | One shared region/line table (MGD) | No fixed split between dual's two tables | ~3–4 model, +3 RTL | Low–Medium | Do, model only, as part of the MGD-style dual variant (47) | Yes (2026-11-15) |
| 17 | RTL synthesis with Cadence Genus (Elliot's choice, 2026-11-14) | Gate and flop counts per mode | ~2 | Medium: Genus reads the SystemVerilog directly. Standard cells: `sky130_scl_9T` (`sky130_tt_1.8_25_nldm.lib`); the gpdk045 kit has no cell timing library | Maybe: license not yet tested | No |

## Metrics

| # | Idea | What it makes more realistic | Days | What carries over | Rec. | Chosen |
|---|---|---|---|---|---|---|
| 18 | Message and byte traffic counts | The headline metric in HSC-style papers | ~1.5 | High: rules already in `docs/metrics.md`; the model emits them (counters in `docs/metrics.md`) | Do | Yes |
| 19 | Latency estimated from counters | Estimated cycles per operation, with published coefficients and a sweep over them | ~1 | High: a script over existing counters | Do | Yes |
| 20 | CACTI area and energy | mm² and pJ instead of raw tracking bits | ~1–2 | High: `tracking_bits` already gives the sizes | Do: CACTI has no tag-only array, so approximate and say so | Yes |

## Workloads

| # | Idea | What it makes more realistic | Days | What carries over | Rec. | Chosen |
|---|---|---|---|---|---|---|
| 21 | Real algorithms on real data: SpMV (SuiteSparse), BFS (SNAP), real tiled GEMM | Real skew and locality without a tracer | ~1–2 for two kernels | High: `dgtrace.py` and presets | Do | Yes |
| 22 | Real programs traced with Valgrind (installed) | Real access streams; the kernel function plays the accelerator | ~3 (capture runs unattended) | Medium: new converter, plus a non-synthetic label in `run_model.py` and metrics | Do, after round 3's workloads (Elliot plans a real-trace step; mechanism open) | Yes (2026-11-15) |
| 23 | PARSEC/SPLASH-3 multithreaded traces | The setting MGD was evaluated in | ~3 | Medium: same converter as 22 | Maybe, with 22 | No (needs 22) |
| 24 | ML accelerator dataflow traces (SCALE-Sim, Timeloop) | Real tile streaming for gemm and llm_decode | ~2–3 | Medium | Do, after round 3's workloads, with 22 | Yes (2026-11-15) |
| 25 | GPU traces (NVBit, Accel-Sim) | Real GPU access streams | ~7+ | Low | Skip: needs an NVIDIA GPU | |
| 26 | CXL.cache device-bias workload and write-up | Today's industry analogue of dual mode's region owner | ~1 | Medium | Maybe | No |

## Experiment method

| # | Idea | What it makes more realistic | Days | What carries over | Rec. | Chosen |
|---|---|---|---|---|---|---|
| 27 | Realistic sizes (4K–64K cache lines) | Real L2 sizes (MGD: 256 KB L2s; HSC: 262,144-entry baseline directory) | ~1–2 | High: config only; the model finds entries by set, so measure replay speed first | Do | Yes |
| 28 | Sweeps of region size, capacity, and dual's split between its tables | The curves reviewers expect | ~1 | High: `compare_modes.py`; only dual's split is fixed in code | Do | Yes. Dual's split only: specified as the fixed-split control of [0009](docs/decisions/0009-mgd-dual-variant.md), not yet implemented; the region-size and capacity sweeps are not specified |
| 29 | 20–30 seeds, confidence intervals, plots | Replaces median and range over 3 seeds | ~1–1.5 | High: 324 runs take 76 s | Do | Yes |
| 30 | Trend comparison with MGD and HSC results | Credibility, with the reasons the numbers differ | ~1–2 | High: trace statistics and sweeps | Do | Yes |
| 31 | Excluding warm-up from counts | Steady-state numbers on long traces | ~0.5 | High | Maybe, with 22–24 or 27 | No |

## Required scope

| # | Idea | What it makes more realistic | Days | What carries over | Rec. | Chosen |
|---|---|---|---|---|---|---|
| 32 | Software-managed baseline (the proposal's fourth mode) | The "why not just flush at handoffs" comparison | ~2 model, no RTL | High: config parses `software`; HANDOFF and flush counters are already specified | Do (required) | Yes |

## After the novelty review

From the 2026-11-15 review ([direction](docs/plans/2026-11-15-novelty-direction.md),
reports in [docs/plans/2026-11-15-novelty-review/](docs/plans/2026-11-15-novelty-review/)).
Items 33–38 are round 3, chosen by Elliot 2026-11-15. For 39–46 the
recommendation is Claude's; the counters from 33–34 decide most of them.

| # | Idea | What it makes more realistic | Days | What carries over | Rec. | Chosen |
|---|---|---|---|---|---|---|
| 33 | Misses by cause: cold, own replacement, true sharing, false invalidation, directory or split replacement, software, permission | Separates coherence misses from cache-capacity misses, which dominate today | ~1 | High: model metrics layer only, kept out of the RTL comparison | Do | Yes (round 3) |
| 34 | Bypass-eligible lookups | Upper bound on what an HSC-style region buffer would save, without building it | ~0.5 | High: same layer as 33 | Do | Yes (round 3) |
| 35 | New workloads: `partitioned_reuse`, `llm_serve_paged`, `agentic_colocate`, `taskq_steal`, `embed_zipf` | Coherence and directory reach matter rather than cache capacity; modern CPU-accelerator sharing; seeds vary addresses | ~2 | High: generator framework | Do | Yes (round 3) |
| 36 | Software HANDOFFs over whole structures, and the software column in `make compare` | Software no longer wins by construction (today's HANDOFFs are range-exact) | ~1 | High: software mode exists | Do | Yes (round 3) |
| 37 | Storage sweep: fractional budgets and the smallest sufficient budget per mode (MGD's method) | Answers "does dual save directory area?" directly | ~0.5–1 | High: `compare_modes.py` | Do | Yes (round 3) |
| 38 | Budget from the total cached lines, so `make compare` runs any agent count and unequal caches | Comparisons at 4–5 agents (row 14 needs it) | ~0.5 | High | Do | Yes (round 3) |
| 39 | Owner bypass: an exact per-agent table of the dual regions it owns; its misses there skip the directory | HSC's region-buffer saving, built from dual's entries; not found in print (MGD §7 calls it future work) | ~1–1.5 model, +4–5 RTL | Medium: new grant bit, revocation on split or eviction, a bypassed entry kept until evicted | Maybe: build if 34 is above about 10% of lookups | |
| 40 | Recently-split Bloom filter (aged; its bits counted in the budget): allocate line entries for regions that split recently, and grant no bypass for them | Fewer allocate-then-split cycles and revocations; safe with false positives, since it only picks between legal paths | ~0.5–1 | Medium | Maybe, with 39 | |
| 41 | Non-inclusive directory with a hidden-sharer counting filter (Stash and Flask style), replacing 11 | Real snoop-filter behavior: evicting an entry no longer kills live copies | ~2–3 model, +1–2 for the filter, +3–5 RTL | Low–Medium: new miss and release rules, broadcast at 4+ agents | Maybe: if 33 shows many directory- or split-replacement misses at small budgets on 35's workloads | |
| 42 | Sectored region entries: per-line sharer and M bits in each region entry | Removes region mode's false invalidations; the equal-bit baseline that tests whether dual's gain is tag sharing or private regions | ~1 model, +2 RTL | High | Do, model only, after 39: region false-invalidation misses are 36–135 per 1,000 records in four two-agent workloads | Yes (2026-11-15, model only). Spec accepted: [0010](docs/decisions/0010-sectored-region.md); implemented in the model, `workloads-v2` and headline-size results in `results/README.md` |
| 43 | Per-region presence filter for probes (RegionScout style) | Cuts probes to agents that hold nothing in the region, at 5 or more agents | ~1 | Medium | Maybe: if `empty_probe_targets` is large at 5+ agents | |
| 44 | Shared last-level cache in front of memory | The real memory hierarchy around the directory | ~5 model | Low | Skip for now | |
| 45 | More workloads from the research: `graph_hybrid`, `kv_offload`, `net_ring`, `stream_join`, `frame_pipeline`, `moe_hybrid` | Broader coverage | ~0.5 each | High: 35's framework | Maybe, after 35's results | |
| 46 | Reframe as a re-evaluation; claim fixes in README, proposal, protocol and results; 8 citations (SAHC, TR-1798, SCT, Cohesion, Giri NOCS 2018, Cohmeleon, Cuesta, RegionScout) | Honest positioning against MGD and HSC | ~0.5–1 | n/a | Do, with Phase 3C | |
| 47 | MGD-style dual variant, model only: one shared pool for line and region entries (16) plus MGD's lazy merge (a line entry evicted with the region owner as its only sharer folds back into the region entry, no probe); today's replacement policy instead of MGD's zcache (simplification). New dual config fields whose off values reproduce today's dual mode, so both run side by side | Tests whether dual's results come from dual-grain tracking or from our two-table, no-merge simplifications (review finding H2; MGD §3.3, §5.6) | ~0.5–1 merge + 1.5–2 pool, model; spec and decision record first | Medium: dual-mode code, budget formula, `compare_modes.py` | Do, after 39 (same dual code) | Yes (2026-11-15). Spec accepted: [0009](docs/decisions/0009-mgd-dual-variant.md); implemented in the model, `workloads-v2` and R2 results in `results/README.md` |

## Rule choices (Elliot, 2026-11-14)

These go into the Phase 0 decision doc.

| Item | Choice |
|---|---|
| 1 | Config `agent_count`, 2–16. The trace just numbers agents; generators decide roles. Presence bits stay a full bit vector. Trace version: 0007 recommends keeping `DGTRACE 1`, since no existing trace changes meaning. Model at any count; RTL at 4 (built: 2 to 16) (item 2) |
| 3 | `cpu_agents`: agents 0..k−1 are CPUs, the rest accelerators. Sizes come from `cpu_cache_lines` and `accel_cache_lines` |
| 4 | Fields `cache_ways`, `directory_line_ways`, `directory_region_ways`. Ways equal to entries means fully associative, so existing test configs are unchanged. Set index = line number (region number for the region table) modulo the set count. Tree pseudo-LRU inside a set, identical in the model and RTL. Headline: caches 8-way, directory 16-way |
| 5 | `dirty_transfer: memory \| forward`. Only an M owner forwards; for a GetS it also writes the line back (MSI has no O). Clean data still comes from memory |
| 6 | `upgrade_grant: data \| permission`. Default `data`, so existing test traces keep their expected counts; comparisons use `permission` |
| 7 | `clean_eviction: notify \| silent`, in every mode. The directory may hold stale presence bits. A probe to a cache without the line is answered "not present" and counted. Dual's rule changes from exact registration to "every copy is registered" |
| 27 | Headline: 4 CPUs (256 KB, 4,096 lines each) and 1 accelerator (1 MB, 16,384 lines), with more agents possible later. Regions of 16 lines (1 KB). Budgets stay `full` and `half`. Today's small sizes stay as test configs |
| 32 | Software rules accepted as written (range-exact HANDOFF, the best case for software; the report says so). Model only. Generators emit the handoffs software needs; a workload that still can't (such as `random`) gets no software column |

Details left for the decision draft: the trace-format version, the pseudo-LRU
bit order, a power-of-two set count, and RTL tests at 2 and 4 agents.
Traffic (18) needs no new choice: the header formula in `docs/metrics.md`
already covers any agent count.

## Phases

Tracks in one phase can run at the same time because they touch different
files. Items in one track run in order.

- **Shared model code:** `coherence_model.cc`, `config.*`, and the specs are
  shared by most model items, so those items share one track per phase.
- **RTL:** a second RTL track needs its own worktree, since only one RTL
  simulation can run per checkout.
- **Elliot's review:** every track lands something for Elliot to review, so
  more tracks mean more review at once.

Only chosen items are in a phase. "Row n" means a row of
[0007](docs/decisions/0007-realism-pass.md). Each phase starts by applying its
rows' rule text to the specs, so the docs and the code change together. Each
phase ends with its checks passing, an independent subagent review, and
Elliot's review.

### Phase 0: rules and independent starts (done 2026-11-14)

| Track | Items | Result |
|---|---|---|
| A. Decision doc | rules for 1–7, 18–20, 27, 32 | 0007 accepted |
| B. Real-data kernels | 21 | `spmv`, `bfs`, `make workload-fetch` |
| C. Setup | 20: CACTI | `make cacti`, part of `make setup` |

### Phase 1: model realism (~4–5 days)

Approved by Elliot 2026-11-14, with the RTL work of Phases 2B and 3B.
Implemented and reviewed, awaiting Elliot's review; the handoff is in
[docs/tasks.md](docs/tasks.md).

Start: spec edits for rows 1, 2, 4, 5, 9 (traffic part), 10, 11, 12, 13.

| Track | Items | Files |
|---|---|---|
| A. Model core, in order | config fields with today's values in every config (row 11) → `agent_count` and `cpu_agents` (rows 1, 2) → sets, ways, and replacement (rows 4, 5) → speed check at the headline size (27) | `model/`, `configs/` (staging needs Elliot's approval) |
| B. Traffic counters and `diagnostics_v4` (row 9), own worktree, merged after A's config step | 18 | `metrics.*`, `result.cc`, counting points in the model |
| C. Generators | N-agent versions of the patterns; presets at the headline size | `workloads/generators/` |
| D. Scripts | `tracking_bits` per row 10 and its tests; budget selection by whole sets; latency script (row 12, 19); CACTI script (row 13, 20) | `scripts/` |

The RTL doesn't change in Phase 1, but `cfg_sv` and the DPI adapter must accept
the new fields. They should reject values the RTL can't run yet (more than 2
agents, set-associative tables) until Phase 2.

Done when `make model-test`, `make workload-test`, `make check`, and an
unchanged `make rtl-test` (its case count is in
[tb/sim/README.md](tb/sim/README.md)) pass, and the headline-size replays run.

### Phase 2: new behavior and RTL (~4–5 days)

Tracks A (2A) and B (2B) are implemented and reviewed, awaiting Elliot's review.

Start: spec edits for rows 3, 6, 7, 8, 15.

| Track | Items | Files |
|---|---|---|
| A. Model protocol, in order | software mode (row 15, 32) → forwarding (row 6, 5) → upgrades without data (row 7, 6) → silent clean evictions (row 8, 7); hand-counted test traces for each | `model/`, `workloads/tests/`, generators (HANDOFFs for software) |
| B. RTL, one simulation at a time | generated `AGENTS` with 4-agent tests (row 3, 2) → set-associative caches and tables with both replacement policies (rows 4, 5) | `rtl/`, `tb/` |

Done when the model tests and `make rtl-test` (new 4-agent and set-associative
cases added) pass.

### Phase 3: evaluation and remaining RTL (~2–3 days)

Track B (3B) is implemented and reviewed, awaiting Elliot's review. Track A
(3A) is reordered after the novelty review: round 3 (items 33–38) first,
then the candidates its counters support (39–43), then the headline
experiment and sweeps below, which are on hold until the new workloads
exist ([direction](docs/plans/2026-11-15-novelty-direction.md#order)).
Track C (3C) is not started and now includes 46.

| Track | Items | Files |
|---|---|---|
| A. Experiments | headline experiment (row 14) → sweeps of region size, capacity, and dual's split (28) → 20–30 seeds, confidence intervals, plots (29) | `compare_modes.py`, `configs/experiments/`, `requirements.txt` (matplotlib) |
| B. RTL, one simulation at a time | direct forwarding with a FwdData channel (row 6), then Upgrade and grants without data (row 7) | `rtl/`, `tb/` |
| C. Write-up | comparison with MGD and HSC (30), then the findings in `results/README.md` | docs |

Done when `make rtl-test` passes with forwarding and upgrade cases, and the
headline results and plots are saved with their run details.

## Sources

The full research reports, with URLs, are in the 2026-11-14 session
scratchpad. These claims come from memory or search summaries only, so check
them before citing:

- Chipyard details
- CVA6's write-through L1
- the Valgrind and Pin trace formats
- SCALE-Sim and Timeloop outputs
