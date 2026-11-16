# Direction after the novelty review

Status: live. Round 3 (items 33–38 in
[IMPROVEMENTS.md](../../IMPROVEMENTS.md#after-the-novelty-review)) is in
progress; the candidates after it wait on its counters and Elliot's choice.
Written 2026-11-15 from two rounds of research agents. Their reports are in
[2026-11-15-novelty-review/](2026-11-15-novelty-review/); they quote file
and line numbers as of 2026-11-15, and label each claim as read, from a
snippet, or recalled.

## What the review found

- **The mechanism is not new.** Dual mode follows the Dual-Grain Directory
  of MGD (Zebchuk, Falsafi, Moshovos, MICRO 2013, §3) in every lookup case,
  simplified to two fixed tables and no merge. Region mode is HSC's region
  directory (Power et al., MICRO 2013) without the region buffer that gives
  HSC its benefit. A probe or Bloom filter is not new either (JETTY,
  RegionScout, Tagless, Flask, Rainbow, Stash).
- **The comparison is distinct but narrow.** No study found compares line,
  region and dual-grain directories plus software on CPU-accelerator
  sharing at equal tracking bits, and every granularity study found used
  2005–2016 workloads. That is the defensible contribution: a
  re-evaluation, not a new design ([synthesis](2026-11-15-novelty-review/1-synthesis.md),
  section "Contribution statement").
- **The first results can't show it yet.** Under the exclusive grant no
  mode beats line mode by more than 3.2%. Most misses are capacity misses
  from the agents' own 64-line caches, identical in every mode
  ([diagnosis](2026-11-15-novelty-review/5-workload-diagnosis.md)); no
  trace needs hardware coherence; region mode has no bypass; dual's split
  is fixed at half.
- **A filter would not help in today's setup:** the directory is exact and
  inclusive, the comparison runs 2 agents, and directory evictions hit
  lines that are already dead. It could help with a directory much smaller
  than the cached data on workloads that reuse it (non-inclusive directory
  with a hidden-sharer filter), at 5 or more agents (per-region presence
  filter), or as a recently-split filter that gates dual's allocation and
  the owner bypass ([filters](2026-11-15-novelty-review/7-filters-and-other-ideas.md)).
- **The one combination not found in print** is the owner bypass: dual's
  region owner used as an HSC-style bypass permission at the accelerator
  (MGD §7 names it as future work). It must be an exact table, not a Bloom
  filter.

## Order

1. **Round 3** (IMPROVEMENTS items 33–38): miss-cause and bypass-eligible
   counters; new workloads sized so coherence matters
   (`partitioned_reuse`, `llm_serve_paged`, `agentic_colocate`,
   `taskq_steal`, `embed_zipf`); software HANDOFFs over whole structures
   and the software column; budgets from the total cached lines (any agent
   count), fractional budgets and the smallest sufficient budget (MGD's
   method).
2. **Decide the candidates from round 3's counters** (items 39–43):

   | Counter | If large | Candidate |
   |---|---|---|
   | bypass-eligible share of lookups (above about 10%) | the owner bypass is worth building | 39, gated by 40 |
   | misses caused by directory or split replacement at small budgets | evicted lines are still in use | 41 (non-inclusive with a filter) |
   | false-invalidation misses in region mode | region tag sharing costs real misses | 42 (sectored region entries, the equal-bit baseline) |
   | `empty_probe_targets` at 5 or more agents | region probes are wasted | 43 (per-region presence filter) |

   Chosen 2026-11-15: 39 (owner bypass, model only; spec 0008), then 47
   (an MGD-style dual variant, model only: a shared pool for both entry
   types plus MGD's lazy merge, beside today's dual mode) and 42 (sectored
   region entries, model only).
3. **Real access streams** (IMPROVEMENTS 22 and 24, chosen by Elliot
   2026-11-15; a scratch spike showed Valgrind traces replay in all four
   modes): real CPU code plus a modeled accelerator dataflow, labeled
   separately from the synthetic workloads.
   - R1 (item 22, ~3 days): `workloads/real/` with programs, a Lackey
     converter fed by a pipe, buffers from a table or a memory-map
     snapshot, phase and window markers, `synthetic: false` manifests that
     `run_model.py` accepts, tests (golden log, splitting, placement,
     HANDOFF ranges, replay in all modes, the no-handoff negative control),
     `make real-trace`; first program: a GEMM pipeline.
   - R2 (item 24, ~2–3 days): SCALE-Sim tile traffic for the same shapes,
     mapped onto the program's buffers; CPU phases from Lackey,
     accelerator phases from SCALE-Sim, HANDOFFs at the boundaries.
   - R3 (~3–4 days): tiny LLM decode with llama2.c (single-threaded,
     TinyStories-sized model); CPU phases for token logic and sampling,
     accelerator phases for matrix multiplies and attention.
   - R4: experiments with configs scaled to the footprint, the storage
     sweep, the software column and plots.
   - Large programs: trace in full, replay only marked windows; warm up by
     replaying the prefix and subtracting its counters (Elliot's choice;
     exact, since replay is deterministic and counters are cumulative); several windows per
     run (SimPoint-style); rebase only touched lines; `--full-check-every
     1000` for long windows.
4. **The row-14 headline experiment and the sweeps** (0007 row 14,
   IMPROVEMENTS 27–29): on hold until the new workloads and the chosen
   candidates exist.
5. **Write-up** (item 46 and Phase 3C): the re-evaluation framing, claim
   fixes, citations, and the comparison with MGD and HSC.
