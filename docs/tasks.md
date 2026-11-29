# Tasks

Running record for agents and authors. Rules are in [AGENTS.md](../AGENTS.md#tasks).
Milestone dates come from [the proposal](proposal.md).

## Now

- [x] **Overnight run 2026-11-15/16**, all items finished (morning summary
  in Done) (Claude orchestrates from
  `prompt_overnight.md`; items A-I). Start: `git status` showed only the three
  expected local files (`docs/subagents.md`, `prompt_overnight.md`,
  `results/README.md`). Item I scheduled with CronCreate (`3 6 16 11 *`,
  one-shot, job `ac6d58f8`), confirmed with CronList: next run 6:03 a.m.
  2026-11-16 (session-only). Frozen HEAD runner:
  `~/claude-scratch/ee544/reference/frozen_model_runner_8354660`.
  - *Reference RTL run* (Claude): done, see Done.
  - *H, R3 llama2.c decode*: done, see Done; five questions under Blocked.
  - *A, counter fix*: done, see Done; three questions under Blocked.
  - *B, specs*: done, see Done; two questions under Blocked.
  - *C2, 0009 hand traces*: done, see Done. Handed to D4 (it owns 0009):
    correct 0009's test text for tests 2, 3, 6, 7, 14, 15 from the README's
    "Where these traces go beyond 0009's wording", fold in `merged-s-probe`,
    add a stale-owner-through-merge test, peaks counted at Commit
    ("published"), then drop the README subsection.
  - *C1, 0010 hand traces*: done, see Done.
  - *D1, sectored model*: done, see Done; three questions under Blocked.
  - *D2, review of D1*: done, see Done.
  - *D3*: done, see Done.
  - *D4, MGD-style dual variant (0009) in the model* (Opus, high): owns
    `model/`, `tb/dpi/dgc_dpi*.cc`, every run config (three new off-value
    fields), `configs/experiments/` (the variant experiment),
    `scripts/compare_modes.py`, `run_model.py`, `cacti_estimate.py` and
    tests, 0009 (test text from C2's list, status) and its implementation
    sentences in the three specs, the Dual variant section of
    `workloads/tests/README.md`; runs `make rtl-test`. Off-value base
    `~/claude-scratch/ee544/reference/frozen_model_runner_postD3`. Done,
    see Done; five questions under Blocked.
  - *D5, review of D4* (Fable, high; read-only, files only under
    `~/claude-scratch/ee544/d5-review/`): done, see Done.
  - *D6, tests for D5's findings* (Opus, medium): owns
    `model/src/invariants.cc` (one `require` and a comment),
    `model/include/dgc/coherence_model.hpp` (comment),
    `model/tests/coherence_model_test.cc`, `replay_test.cc`, its README,
    `scripts/test_compare_modes.py`, `test_model_runner.py`; scratch
    `~/claude-scratch/ee544/d6/`; runs `make rtl-test` once. Done, see Done.
    Then Claude built `~/claude-scratch/ee544/reference/model-postD6` (rc 0;
    runner copied to `frozen_model_runner_postD6`).
  - *E-runs, comparisons* (Opus, medium): owns only `~/claude-scratch/ee544/e/`;
    `make compare` on `workloads-v2`, `-bypass`, `-sectored`, `-variant`
    (COMPARE_JOBS=4, model build `model-postD6`), sectored at headline sizes
    (scratch experiment), the R2 `gemm_pipeline 32 4` trace in every mode
    and variant. Done, see Done. *E-write* (Sonnet, high; owns only
    `results/README.md`): done, see Done.
  - *G, RTL at the headline sizes* (Opus, medium): owns only
    `~/claude-scratch/ee544/g/` plus the repo build/run directories `make
    sim` writes; holds the RTL lock. Done, see Done; three questions under
    Blocked. All items finished; morning summary is the newest Done entry.
  - *F, RTL latency across modes* (Opus, medium): owns new
    `scripts/rtl_latency.py` and its test, a `make rtl-latency` target
    (Makefile, `make help`, README line), `scripts/README.md` line,
    `rtl_test.py` only if needed, the new "RTL latency across modes"
    section of `results/README.md`; scratch `~/claude-scratch/ee544/f-latency/`;
    holds the RTL lock. Started now because D4 ran D's last `make rtl-test`
    (D6 changes tests and docs only). Done, see Done; three questions under
    Blocked.
  - *I, concurrency plan*: done, see Done; six questions in the plan.

- [ ] **Owner bypass, model stage**: done (see Done); open: the `silent`
  run, the three missing peak values in the hand-trace README, the RTL
  decision. (0008 accepted 2026-11-15; two agents started 2026-11-15):
  - *Hand-counted traces* (Sonnet, high; from the spec only, never runs the
    model): owns new `workloads/tests/owner-bypass-*-v1.trace` and their
    section in `workloads/tests/README.md`.
  - *Model implementation* (Opus, high): owns `model/`, the spec sections
    of 0008 (folds in the proposed markers), DPI/`dgc_cfg_sv` rejection,
    config off values, `compare_modes.py`, the model tests that wire in the
    hand traces; runs `make rtl-test`; a workloads-v2 bypass run into
    `~/claude-scratch/ee544/bypass/`.

- [ ] **Plans for items 47 and 42**: written (see Done); 10 open questions
  wait for Elliot. (Fable, high; started 2026-11-15; docs only): new `docs/plans/2026-11-15-mgd-dual-variant.md` and
  `docs/plans/2026-11-15-sectored-region.md`, each ending with open
  questions for Elliot. Edits nothing else.
- [ ] **R2: SCALE-Sim accelerator traces, plus a streaming `TraceBuilder`**:
  done (see Done); open: Elliot accepts the R2 rules and the venv change.
  (Opus, high; started 2026-11-15): owns `workloads/real/`,
  `workloads/generators/dgtrace.py` (TraceBuilder only) and its tests,
  `requirements.txt` (SCALE-Sim pinned), `workloads/workloads.mk`, its
  `make help`/`README.md` lines, the manifest text in `docs/metrics.md`.
  Generator hashes must not change.

- [ ] **Post-round-3 subagents** (2026-11-15): all five finished (results
  write-up, shared compare binary, R1, RTL latency fields, owner-bypass
  spec), and R1 is merged; see Done. None running. Remaining: Elliot
  accepts 0008 before the bypass model stage; R1's and the latency agent's
  open questions; the R1 worktree can be removed.

- [ ] **Round 3: measurement, workloads, software column** (Elliot approved
  2026-11-15; Claude orchestrates; items 33–38 of
  [IMPROVEMENTS.md](../IMPROVEMENTS.md#after-the-novelty-review), plan:
  [direction](plans/2026-11-15-novelty-direction.md)). Briefs and shared
  rules: session scratchpad `round3/`. Running in parallel:
  - *Measurement*, done (see Done) (Opus, high; owned `docs/metrics.md`, `model/`, new
    traces and sections in `workloads/tests/`): miss-cause counters (each
    demand miss gets one cause: cold, own replacement, true sharing, false
    invalidation, directory or split replacement, software, permission)
    and a bypass-eligible lookups counter (upper bound on an HSC-style
    region buffer's saving), model-only, kept out of the RTL comparison.
  - *Workloads*, done (see Done) (Opus, high; owned `workloads/generators/`, new
    `configs/workloads/` files): `partitioned_reuse`, `llm_serve_paged`,
    `agentic_colocate`, `taskq_steal`, `embed_zipf`, tiny and small
    presets for 2 agents with equal caches (today's `make compare` setup),
    sized so coherence matters, seeds that vary addresses, and a
    `structure_handoffs` option so software HANDOFFs can cover whole
    structures. Uses a frozen model runner (`round3/runner-snapshot/`) so
    the model edits don't disturb it.
  - Then: *compare* (Opus, high; widened by Elliot 2026-11-15; brief
    `round3/prompt-compare.md`): budget as a factor of the total cached
    lines of all agents, so any agent count and unequal caches work (the
    existing experiments' factors adjusted so their runs stay identical);
    fractional budgets and a "smallest sufficient budget" summary (MGD's
    method); the software column; the new counters in the summary; a new
    `workloads-v2.yml` experiment, plus a 4-5 agent one if the generators
    allow. Then an independent review (Opus), and Claude's final checks
    (model-test, workload-test, check, the full RTL regression, the new
    comparison into `results/`).
  - Decision taken (Elliot agreed): the new small presets target 2 agents
    with equal caches; the compare agent lifts that limit for later runs.

- [ ] **Move bulky scratch off `/tmp`** (Elliot approved 2026-11-15; reference
  data copied 2026-11-15, see Done; remaining: point future briefs there): new
  rule in `AGENTS.md` ("Concurrent agents"): bulky scratch goes under
  `~/claude-scratch/ee544/` (created). After the five running agents finish,
  Claude moves the session's reference runs and comparison scripts there
  (`baseline/`, `final/rtl-after/`, `regress/rtl-after/`,
  `regress-fix/rtl-after/`, `compare_results.py`, `p2b1/compare_cycles.py`,
  `model_baseline.sh`, `round3/` results, `par/valgrind/`) and points
  future briefs at it.

- [ ] **Realism pass** ([0007](decisions/0007-realism-pass.md),
  [IMPROVEMENTS.md](../IMPROVEMENTS.md#phases), items 1–46): Phases 1, 2A,
  2B and 3B are implemented, reviewed, committed (8b2ca5e, 635baf9) and
  merged to `main` (PR #2); see Done. Phase 3A is reordered after the
  novelty review (round 3 under Now, then the candidates its counters
  support; the row-14 headline run is on hold), and 3C is not started.
  Joydeep still needs to see 0007 rows 1, 8 and 15 (Elliot arranges it).
  - "Unchanged", for agents changing the model: existing traces, hand
    counts in `workloads/tests/README.md`, and expected values in tests stay
    identical, and the existing counters of every baseline run match.

- [ ] Tell Joydeep about 0003. Elliot answered its questions and is building
  both the directory and the cache.
- [ ] Repository simplification:
  [the plan](plans/2026-11-03-repository-simplification.md) is partly done (its
  checkboxes are current). Elliot picks the remaining sections and answers its
  four decisions. Concurrency and forwarding stay planned (Elliot, 2026-11-05).
## Next

The ranked future work is in [IMPROVEMENTS.md](../IMPROVEMENTS.md#after-the-novelty-review)
(items 33–46) and the [direction after the novelty review](plans/2026-11-15-novelty-direction.md).

- [ ] Round 3 (items 33–38): in progress, see Now.
- [ ] Owner bypass (39), model only: model stage done and `workloads-v2`
  and R2 results written (overnight). Open: whether its table bits count
  in the budget, the R2 `dual_bypass` diagnosis, and the RTL decision.
- [ ] MGD-style dual variant (47), model only: implemented, reviewed and
  run on `workloads-v2` and R2 (overnight D4-D6, E). Open: the
  `agents4-tiny` and headline-size variant runs (sizes question 2), plots.
- [ ] Sectored region entries (42), model only: implemented, reviewed and
  run on `workloads-v2`, `agents4-tiny` and the headline sizes (overnight
  D1-D3, E). Open: plots.
- [ ] Directed trace for region-mode permission misses caused by
  coherence, and the exclusive-grant case (only property-tested today),
  after the bypass agent is done with the model tests.
- [ ] Next commit (after the bypass lands): Elliot chose to publish every
  never-committed doc except `HANDOFF.md` (deleted 2026-11-15): `AGENTS.md`,
  `CLAUDE.md`, `IMPROVEMENTS.md`, `docs/proposal.md`, `docs/tasks.md`,
  `docs/task-log/`, `docs/plans/`, `results/README.md`, the `summary.md`
  files, `docs/decisions/0008-owner-bypass.md`, `workloads/real/README.md`,
  `docs/stretch-goals.md`. Never stage `docs/subagents.md` (private to
  Elliot; no published doc links to it).
- [ ] Choose among items 40, 41 and 43 (recently-split filter,
  non-inclusive directory with a filter, per-region
  presence filter) from round 3's counters; the
  [direction](plans/2026-11-15-novelty-direction.md#order) maps each counter
  to its candidate.
- [ ] Real access streams (items 22 and 24, chosen by Elliot): R1-R4 in
  the [direction plan](plans/2026-11-15-novelty-direction.md#order). R1
  done and accepted; R2 (SCALE-Sim) done, waiting for Elliot to accept its
  rules and the venv change; R3 (llama2.c decode) done overnight, five
  questions under Blocked. Next R4: real traces in `make compare`
  (`compare_modes.py` assumes synthetic today).
- [ ] Move the RTL latency fields' writing from `tb/dpi/dgc_dpi.cc` into
  `model/src/result.cc` (Elliot, 2026-11-15), after the bypass agent is done
  with `model/`; then `make rtl-test`.
- [ ] Row-14 headline experiment and the sweeps (0007 row 14, items 27–29):
  on hold until the new workloads and chosen candidates exist. First steps
  (confirmed 2026-11-15): set `configs/workloads/workloads-headline.yml` to
  row 14's `dirty_transfer: forward` and `upgrade_grant: permission`; replay
  with `--full-check-every 1000`; elaborate the RTL at the headline set
  counts (tried overnight by G: needs the SVA decision under Blocked);
  bigger presets (the faster data check now allows them). When
  Elliot next edits 0007: row 2's "inactive" becomes "unused but
  validated", and the Consequences power-of-two line follows rows 4 and 10.
- [ ] Repository simplification items 2 and 3 (decided 2026-11-15, see the
  [plan](plans/2026-11-03-repository-simplification.md#decisions-needed)):
  ASCII-only run configs and removing the model's poisoning, after the
  bypass agent is done with `model/` and `configs/`.
- [ ] Write-up (Phase 3C and item 46): the re-evaluation framing, claim fixes,
  citations, the comparison with MGD and HSC.
- [ ] Review and accept the latency rules in
  [metrics](metrics.md#latency-and-software-maintenance) (still review draft).
  This gates latency fields in RTL results for every mode; the proposal lists
  latency as a comparison metric. The RTL reports `latency_cycles` and `make
  rtl-latency` tabulates it per mode (overnight F); the model reports none.
- [ ] Joydeep reviews 0007 rows 1, 8 and 15 (Elliot arranges it).

## Later — planned protocol evolution (not v1)

Approach and order are in [0002](decisions/0002-line-mode-acceptance.md)
and [protocol.md](protocol.md#planned-evolution).

- [ ] Transient states and concurrent requests, line mode first (blocking
  directory with per-line busy state, new trace version with dependencies).
  Stretch goal after dual-grain RTL works; tell Joydeep, since it widens scope.
- [ ] Region/dual concurrency, with splits still freezing the directory.
- [ ] MGD-style dual variant: moved to Next (IMPROVEMENTS item 47, chosen
  2026-11-15). MGD's slides: one skew-associative structure, one lookup,
  equal replacement preference for both entry types; tradeoffs in
  [0005](decisions/0005-dual-mode-acceptance.md) (Tables and Merging rows).

## Blocked / needs decision

- **RTL at the headline sizes** (overnight G, 2026-11-16; nothing waits on
  it until a headline RTL run is wanted):
  1. How to build it: the per-slot and per-set SVA (about 375k assertions
     at line x1) keeps `vcs1` compiling past 45 minutes (9.7 GB). Suggest a
     define (`SYNTHESIS` or a new `DGC_NO_SLOT_SVA`) for headline runs only;
     the regression keeps every assertion and the model comparison still
     checks every record. Other side: the headline run then has weaker
     internal checks; or rewrite the per-slot checks as one procedural loop
     of immediate assertions (an RTL change to re-verify).
  2. About 39 ms per record at x1 even without the SVA (the testbench
     reports every slot and entry per record; the full 704,493-record trace
     would take ~7.6 h). Suggest RTL runs a cut of a few thousand to tens
     of thousands of records; the model runs the whole trace. Other side: a
     report interval like the model's `WORKLOAD_FULL_CHECK_EVERY`
     (testbench and adapter change).
  3. D6's new invariant (a merged S copy under a set presence bit must be
     clean) has no sentence in 0009 or `docs/protocol.md`. Suggest one line
     in 0009's merge rules (a merge takes only S copies, which are clean).
     Other side: leave it implied by the merge eligibility rule.
  4. Non-power-of-two set counts (x1 region 2,479 sets; dual 942 and 713),
     which `docs/protocol.md` says RTL tests avoid, passed at 1/8, 1/4 and
     x1. Suggest accepting them and updating that sentence. Other side:
     round RTL configs to power-of-two sets.

- **Results write-up follow-ups** (overnight E-write, 2026-11-16; none
  blocks):
  1. Do the owner bypass's 736 table bits count against the budget? Suggest
     reporting both, as now (0008 row 13 keeps them beside the caches).
     Other side: charging them is the honest equal-storage comparison (it
     turns `partitioned_reuse` x0.5 from 68 into 456 misses per 1,000; a
     smaller bypass table was never tried).
  2. Move `e/experiments/headline-sectored.yml` into `configs/experiments/`
     so it can be regenerated? Suggest yes (cheap to rerun). Other side:
     one more experiment file to keep accurate.
  3. Diagnose R2's `dual_bypass` (542 coherence-caused misses vs dual's 366)
     before citing it? Suggest yes. Other side: the README already flags it
     as unexplained.

- **Comparison follow-ups** (overnight E-runs, 2026-11-16; none blocks):
  1. R2 was generated with `REAL_CONFIG=configs/workloads/workloads-small-plru.yml`
     (the workloads-v2 base) instead of the default; the generator reads only
     fields equal in both, so only the manifest's config hash differs. Keep
     (names the replay's base). Other side: the default matches the README.
  2. R2 counters cover the whole trace, cold start included (`steady`
     window from seq 9029). Suggest also reporting the steady window.
     Other side: whole-run totals keep it comparable with the other runs.
  3. `dual_bypass_charged` was added to R2 (2,508 bits left for tables, not
     equal storage with dual). Keep beside `dual_bypass`. Other side: drop
     it from a single-budget table to avoid confusion.
  4. `plot_results.py` omits region_sectored and every bypass and variant
     mode (also sectored follow-up 2). Suggest extending its mode list.
     Other side: separate per-experiment figures keep the main ones readable.

- **0009 review follow-ups** (overnight D5, 2026-11-16; none blocks):
  1. Reject duplicates in `dual_line_shares` (and `modes`, `seeds`) in
     `load_experiment`? Suggest yes: `[25, 25]` gives two runs with one
     `run_id`. Other side: nothing is known to break downstream.
  2. A spec-only hand count for the stale-mark-through-merge cases (0009
     test 17 and D5's two traces)? Suggest yes if bypass-with-merge
     results will be reported: the values came from the implementer, and
     D5's recount shares its reading. Other side: the planned variant
     experiment has bypass off.

- **`make rtl-latency` placement** (overnight F, 2026-11-16; none blocks):
  1. Its test runs in `estimate-test`, not `model-test` (`model/model.mk`
     was outside F's files). Suggest also adding it to `model-test` after
     `test_cacti_estimate.py`. Other side: leave it, though `estimate-test`
     now covers a script that is not an estimate.
  2. `tb/sim/README.md` does not mention the target. Suggest one line next
     to `make rtl-test`. Other side: README.md and `scripts/README.md`
     already describe it.
  3. Default experiment `mode-compare-tiny.yml` (7 presets). Keep (matches
     the model comparison). Other side: a new experiment with all 12
     RTL-proven tiny presets shows more coherence-driven latency.

- **MGD-style variant follow-ups** (overnight D4, 2026-11-16; implemented as
  the suggestion, none blocks):
  1. A none region entry holding a merged stale bit, when replaced, sends a
     per-bit ProbeI to the owner that counts once in `bypass_stale_probes`
     and ends the mark. Keep (suggested): same as a replaced line entry.
     Other side: it is a replacement probe, not a demand probe.
  2. CACTI lookups for the pool: one read per demand (code and docstring).
     Suggest stating it in `metrics.md` "Area and energy estimate". Other
     side: two reads (line set and region set) is closer to the energy spent.
  3. `P`, `peak_pool_over_capacity` and the `dual_variant` per-1,000 columns
     now appear in every experiment's CSVs. Keep (zeros elsewhere). Other
     side: wider CSVs for experiments without the variant.
  4. `dual_line<p>` modes come only from `dual_line_shares`; listing
     `dual_line25` under `modes` is rejected. Keep (one way). Other side:
     naming a mode directly is the more obvious spelling.

- **Concurrency plan, six questions** (overnight I, 2026-11-16; proposed,
  nothing waits on them now): in
  [the plan](plans/2026-11-16-concurrency.md#open-questions-for-elliot),
  each with a recommendation and the other side (reference for overlapping
  runs; racy v2 traces; arbitration; keeping the split freeze; what an
  overlapping run reports; busy until Commit vs unblock at the grant).
  Accepting it needs a decision record, and Joydeep should hear of it
  (scope).

- **Sectored region follow-ups** (overnight D1, 2026-11-16; none blocks):
  1. Saved region-mode results from before 0010 make `cacti_estimate.py`
     fail (`directory_tables` reads `config["region_entry"]`). Suggest keep
     (the `owner_bypass_entries` precedent; rerun old results). Other side:
     treat a missing key as coarse so old results still load.
  2. `plot_results.py` plots only line, region and dual, so `region_sectored`
     rows are silently left out. Suggest giving it a style when E runs.
     Other side: keep figures to three modes, sectored in tables only.
  3. `dgc_cfg_sv` emits no SV constant for `region_entry`. Suggest keep (it
     is rejected unless coarse, like the bypass fields). Other side: emit and
     check it in `pkg_check`.

- **`bypass_stale_probes` edges** (overnight A, 2026-11-15; implemented as
  the first option of each, nothing waits on them):
  1. Line-table victim probes to a stale owner count. Keep (suggested):
     "every probe" covers them and a resync would save them. Other side: their
     cause is `split_replacement`, so a split-only reading of resync cost
     omits them. (C2 raised the same question independently from the spec;
     its 0009 traces avoid the case, so none of its counts depends on it.)
  2. Sweeps stay out (in `bypass_sweep_probes`). Keep (suggested): they have
     their own counter and are replacement probes. Other side: a sweep of a
     lingering entry whose owner holds nothing is also bypass-only and a
     resync would save it; today it shows only in `empty_probe_targets`.
  3. An owner that really held the line at the split counts only at the
     split. Keep (suggested): its later registration is real. Other side:
     without the bypass the split would have moved a set presence bit
     instead of probing at all.

- **Sizes for the new variants' extra runs** (overnight B, 2026-11-15; neither
  blocks the model work; E ran question 1's suggestion; for question 2 it
  ran `workloads-v2` only, so the `agents4-tiny` and headline-size variant
  runs are not done):
  1. 0010's one headline-size run (A = 5, R = 16): which workload and
     budget? Suggest `flag_queue-headline` and `random-headline`, one seed,
     modes line, region, region_sectored, dual, at x1 and x0.25: at x1 the
     sectored table (6,784 entries) exceeds every headline footprint (about
     4,096 regions, arithmetic), so x1 alone may replace nothing. Other side:
     one workload at x1 is the literal answer and cheapest; the size table
     already shows the cost scaling.
  2. Run 0009's variant beyond `workloads-v2`? Suggest `workloads-v2` first,
     then `agents4-tiny` at x2-x0.5 and the headline sizes with 0010's run
     (the pool's padding matters only there: 33-bit slot vs 23-bit line
     entry). Other side: `workloads-v2` alone answers the review's question.

- **R3 (llama2.c decode), five questions** (overnight H, 2026-11-15; R3
  itself works with a scratch config):
  1. Accept the proposed GEMM markers, pinned inputs and LLM-decode rules
     (`workloads/real/README.md`)? Suggest yes; other side: markers mean
     editing the program, where R2's `PROGRAMS` table entry does not (but a
     table does not scale to per-position attention shapes).
  2. Add `configs/workloads/workloads-small-2m.yml` (`workloads-small` with
     `memory_bytes: 2097152`) so `make llama-trace` has a default config?
     Suggest yes; other side: no new config, pass one each time (the weights
     alone exceed 1 MB, so the model cannot shrink to fit).
  3. Elementwise ops on the CPU (now) or fused into the accelerator? Suggest
     CPU for now (follows the task's split, honest about SCALE-Sim's scope);
     other side: real accelerators fuse them, which would cut 50 of 52 phase
     changes per token and changes the sharing story and software mode.
  4. Commit llama2.c-derived code: answered yes by Elliot (2026-11-16);
     `workloads/real/llama_decode.c` is staged.
  5. R2's manifest `accelerator_model` is now a `gemms` list: acceptable?
     Suggest yes (trace bytes unchanged, nothing reads it); other side: keep
     the old keys when there is one shape (a special case).

- **Project framing (Elliot deferred it on 2026-11-15 for one to two weeks,
  until the owner-bypass results are in).** Proposal: an equal-storage
  re-evaluation of line, region and dual-grain directories plus software
  for CPU-accelerator sharing (the mechanism is MGD's, simplified), possibly
  plus the owner bypass as one new mechanism if it wins clearly.
  `results/README.md` is already written in the re-evaluation framing
  (uncommitted). The experiments the review ranked are done or chosen
  (round 3, items 39, 42, 47). Research:
  [novelty review](plans/2026-11-15-novelty-review/1-synthesis.md).

## Done

- 2026-11-16 — **Staged the overnight work** (Claude, on Elliot's word: all
  configs, the listed Markdown, and `llama_decode.c`, which answers R3
  question 4 as yes). `git add` by explicit path (a broad `git add -u` was
  refused by the permission check): 147 files. Not staged: `docs/subagents.md`,
  `prompt_overnight.md`, `results/README.md`. Nothing committed.

- 2026-11-16 — **Overnight run: morning summary** (Claude; items A-I of
  `prompt_overnight.md`, all finished; details in the entries below).
  - *Finished, with checks*: reference RTL run 955/955. H: R3 llama2.c
    decode traces (stories260K) work. A: `bypass_stale_probes` equals hand
    counts; off values 0 differences; RTL 0 differences. B: specs 0010 and
    0009 accepted under the overnight rule (no departures). C1, C2: 10 and
    21 hand-counted traces. D1: sectored region entries, every hand count
    matched, RTL 955/955 0 differences. D2: review, 18.6M fuzz records, 0
    failures. D3: survivors caught but 2 harmless, `make model-test` rc 0.
    D4: MGD-style variant, all 21 hand traces matched, off values 0
    differences, RTL 955/955 0 differences. D5: review, 93.5M fuzz records,
    0 failures, no correctness bug. D6: in-scope survivors caught, one new
    invariant, `make model-test` rc 0 (9,433,426 checks), RTL 955/955 0
    differences, cycles 0 differ. F: `make rtl-latency` 252/252. E: 1,987
    compare runs and 12 R2 replays rc 0; `results/README.md` updated, 23
    numbers cross-checked; the 0009 variant ran on `workloads-v2` only (the
    `agents4-tiny` and headline-size variant runs B suggested were not run).
    G: line and dual x1 do not build with the RTL's per-slot SVA (stopped at
    45 minutes; region x1 not tried); in a scratch copy with
    `+define+SYNTHESIS` all three pass 3,000 records at x1 (dual also
    30,000), but with no directory evictions, so table replacement was not
    exercised at x1. I: concurrency plan written. Checks on the final tree:
    D6's `make model-test` and `make rtl-test` (after the last source
    change); Claude's `taskset -c 24-31 make workload-test` rc 0 and `make
    estimate-test` rc 0; `make check` rc 0 (70 docs, 1,020 links). Claude
    also set IMPROVEMENTS items 42 and 47 to "implemented in the model".
  - *Uncommitted*: 150 paths, nothing staged. Proposed staging (source and
    test traces): `Makefile`, `model/model.mk`,
    `model/include/dgc/{coherence_model,config,metrics}.hpp`,
    `model/src/{coherence_model,config,invariants,metrics,result}.cc`,
    `model/tests/{cfg_sv_test,coherence_model_test,parser_test,replay_test}.cc`,
    `tb/dpi/dgc_dpi.cc`, `tb/dpi/dgc_dpi_test.cc`, `tb/sim/vcs.mk`,
    `scripts/{cacti_estimate,compare_modes,run_model,rtl_latency}.py`,
    `scripts/test_{cacti_estimate,compare_modes,model_runner,rtl_latency}.py`,
    `workloads/workloads.mk`,
    `workloads/real/{real_trace,scalesim_kernel,test_real_trace}.py`, the 32
    new `workloads/tests/*.trace` (21 `dual-variant-*`, 10 `sectored-*`,
    `owner-bypass-stale-probe-v1`). Hold `workloads/real/llama_decode.c`
    until R3 question 4 (llama2.c-derived code). Configs, Elliot's choice:
    the 59 modified `configs/**/*.yml` (off values for `region_entry`,
    `dual_merge`, `dual_pool_entries`, `dual_pool_ways`), new
    `configs/experiments/{workloads-v2-sectored,workloads-v2-variant,agents4-tiny-sectored}.yml`,
    and `tb/sim/pkg_check/{agents16,sets,wide}.yml`; the model reads every
    field, so source without the config edits fails the tests. Markdown,
    Elliot's choice: `README.md`, `IMPROVEMENTS.md`, `configs/README.md`,
    `scripts/README.md`, `model/include/README.md`, `model/tests/README.md`,
    `workloads/real/README.md`, `workloads/tests/README.md`,
    `docs/{README,protocol,configuration,metrics,tasks}.md`,
    `docs/decisions/{README,0008-owner-bypass}.md`, new
    `docs/decisions/0009-mgd-dual-variant.md` and `0010-sectored-region.md`,
    `docs/plans/2026-11-15-{mgd-dual-variant,sectored-region}.md`, new
    `docs/plans/2026-11-16-concurrency.md`. Local, never staged:
    `docs/subagents.md`, `prompt_overnight.md`, `results/README.md`. Also
    left by G: about 11 GB under `build/vcs-nodebug/line_trace/` (ignored).
  - *Tokens* (subagents, from completion notices): H 294,425; A 214,652; B
    340,456; C1 302,292; C2 417,196; D1 458,850; D2 421,629; D3 196,209; I
    276,769; D4 574,985; D5 368,717; F 183,686; D6 276,152; E-runs 142,393;
    E-write 187,106; G 166,286. Total 4,821,803 (Fable 1,407,571, 29%),
    plus Claude's own orchestration, which no notice reports. Over the
    expected 3-4 million: D4 and the two reviews were the largest.
  - *Pending decisions*: 39 under Blocked (40 numbered items, the plot
    question listed twice; includes the deferred project framing); none
    blocks anything running. First three: "Results write-up follow-ups" 1
    (bypass table bits in the budget), "RTL at the headline sizes" 1
    (headline build without per-slot SVA), "R3 (llama2.c decode)" 4
    (committing llama2.c-derived code).

- 2026-11-16 — **RTL at the row-14 headline sizes** (overnight G; Opus,
  medium; exploration, no fixes; files in `~/claude-scratch/ee544/g/`).
  Configs at x1 (budget 753,664 bits; 5 agents, 8-way caches, 16-way
  tables, `tree_plru`, exclusive, forward, permission, notify): line L
  32,768; region E 39,664; dual L 15,072 / E 11,408. `dgc_cfg_sv` accepts
  all three; the RTL subset rejects only row 14's `clean_eviction: silent`.
  Repo as is (`make sim-build TEST=line_trace`, `SIM_DEBUG=0`, `taskset -c
  24-31`, `timeout 2700`): line x1 and dual x1 rc 124 at 45 minutes, no
  `simv`, `vcs1` at 9.7 and 8.4 GB, VCS `WARN_MAX_SVA` (>16,384 assertions)
  in `dgc_line_cache.sv:43` and `dgc_line_dir.sv:63`; region x1 not tried
  (projected ~3 h). Compile time grows about 3x per doubling (1/8: 186-327
  s; 1/4: 557-1,089 s). `make sim` 3,000 records of `random-headline` seed
  1 with full SVA: PASS in all three modes at 1/8 and 1/4. Scratch repo copy
  with `+define+SYNTHESIS` (RTL SVA off; bound checks and model comparison
  stay): x1 compiles in 7.6 s, 3,000 records PASS in all three modes, dual
  30,000 records PASS (39 ms per record; no directory evictions at that
  length). Left in the repo: about 11 GB of builds under
  `build/vcs-nodebug/line_trace/` (two incomplete), and `runs/line_trace/`
  replaced. It briefly wrote three configs into `configs/` (wrong working
  directory) and moved them out; Claude checked `git status configs/`:
  unchanged. VCS itself puts its temporary compile files under `/tmp`.

- 2026-11-16 — **Results write-up of the variants** (overnight E-write;
  Sonnet, high; `results/README.md` only, local). New section "Variants and
  a real trace (model only)" before the RTL latency section: run table,
  owner bypass (x1, x0.5, x2 lookups and stale probes), lazy merge, pool
  and the 25/50/75 control with smallest sufficient budgets, sectored on
  `workloads-v2` and at headline sizes, R2 in 12 modes, a plots note; small
  edits to the intro, Terms, Findings item 1, Regenerating, Limitations and
  a status note above the candidates table. Framing unchanged. Cross-checked
  20 numbers against `raw.csv`, 3 against `summary.csv`, R2 against
  `result.json`, all matching. `make check` rc 0 (70 docs, 1,020 links).
  Noted: RUNS.md's "false invalidations" are lines removed, not the misses
  they cause; the RTL latency section cites Git `8354660` while Findings
  cites `635baf9`.

- 2026-11-16 — **Comparisons with every variant** (overnight E-runs; Opus,
  medium; model only, output in `~/claude-scratch/ee544/e/`, record in
  `e/RUNS.md`). Model build `~/claude-scratch/ee544/reference/model-postD6`
  (38 inputs hashed equal to the tree, not rebuilt). `taskset -c 24-31 make
  compare COMPARE_JOBS=4 COMPARE_EXPERIMENT=…`: `workloads-v2` 432/432
  (20.8 s; `summary.csv` equals the repo's `results/workloads-v2/` in every
  shared column), `-bypass` 243/243, `-sectored` 540/540, `-variant`
  756/756, scratch `e/experiments/headline-sectored.yml` (flag_queue- and
  random-headline, seed 1, x1 and x0.25) 16/16 (61.7 s); all rc 0. R2:
  `make real-trace` `gemm_pipeline 32 4` with `REAL_SCALESIM=1` (36,116
  records), then `make model-run` in 12 modes from the x1 configs of
  `handoff-small` seed 1, all rc 0, table `e/r2-table.md`. `make plots` rc 0
  for all five; the plots omit region_sectored and every bypass and variant
  mode. R2 at x1, coherence-caused misses per 1,000 records: line 10.11,
  region 2.83, region_sectored 2.66, dual 10.14, dual_merge 9.94, dual_pool
  3.79, dual_pool_merge 3.74, dual_line25 14.57, dual_line75 10.83,
  dual_bypass 15.01, software 2.66 (one real trace, modeled accelerator).

- 2026-11-16 — **Tests for the 0009 review's findings** (overnight D6; Opus,
  medium; no behavior change). `invariants.cc`: a merged S copy under a set
  presence bit must be clean (new `require`); comments fixed there and in
  `coherence_model.hpp`. `coherence_model_test.cc`: new group
  `dual-variant-invariants` (i01, i03, i04, i05, i07, i08 and the new
  require, each next to a snapshot that validates). `replay_test.cc`:
  `pool_touch_order` (m22; expected `directory_replacement` 2 derived by
  hand from 0009's touch rule before running), `merged_stale_owner_regressions`
  (x09, x12; regression values, not hand counts), exact `dual_variant` JSON
  for merge-shared (r01). `test_compare_modes.py`: pool and share edges
  (y06-y09, y13 from `metrics.md`'s floor rule), variant modes only (y14,
  y26), variant summary (y21, y23). `model/tests/README.md` updated. Every
  in-scope survivor killed in a scratch copy (`~/claude-scratch/ee544/d6/`).
  `taskset -c 24-31 make model-test` rc 0 (core 34 groups, replay 37 groups,
  9,433,426 checks); `make check` rc 0; `make rtl-test` 955/955,
  `compare_rtl_runs.py` vs `reference/rtl-runs/8354660` 947 files 0
  differences, `compare_cycles.py` vs D4's run 625,642 lines 0 differ; off
  values vs `frozen_model_runner_postD4` 0 differences (the same 198 runs
  fail identically on both sides, `.err` byte-identical).

- 2026-11-16 — **Review of the MGD-style variant** (overnight D5; Fable,
  high; read-only, files under `~/claude-scratch/ee544/d5-review/`, index
  `RESULTS.txt`). No correctness bug, no spec/code mismatch; every pool and
  fixed-split size row in `metrics.md` and the 756-run count re-derived by
  hand. Reproduced D4's `make model-test` numbers (37 groups, 9,433,419
  checks) from a scratch build. Fuzzer (dual only, one-step spec oracle,
  data checked against last-write memory): 240,000 configs / 62.4M records,
  plus 120,000 / 31.1M with the model's scoreboard, plus pool vs two tables
  3.2M compared, all 0 failures; off values vs `frozen_model_runner_postD3`
  6,000 configs, 0 differences; `compare_modes.py` sizes 17,167 cases, 0.
  Mutants: C++ 61, 13 survive (10 missing tests, 3 harmless or unreachable);
  Python 31, 12 survive (8 missing tests, y13 a one-bit rounding case, 3
  harmless). Low findings: a merged S copy is never required clean
  (unreachable, 93.5M records); missing tests for pool touch order, the
  stale mark through a merge, `dual_variant` JSON values, six negative
  invariant cases and eight `compare_modes.py` paths; two stale comments.
  Handed to D6.

- 2026-11-16 — **RTL latency across modes** (overnight F; Opus, medium).
  New `scripts/rtl_latency.py` (reuses `rtl_test.py`'s pool, locks and
  pinning; configs from `compare_modes.expand` on
  `configs/experiments/mode-compare-tiny.yml`; modes outside the RTL subset
  skipped and named; a group counts only if every mode passed) and
  `scripts/test_rtl_latency.py` (5 tests, in `estimate-test`); `make
  rtl-latency` in `tb/sim/vcs.mk` (`RTL_LATENCY_EXPERIMENT`,
  `RTL_LATENCY_SEEDS`, `RTL_LATENCY_OUT`), `make help`, README and
  `scripts/README.md` lines; new "RTL latency across modes" section in
  `results/README.md`. `rtl_test.py` unchanged, so `make rtl-test` not
  rerun. Commands: `make model-build` up to date; `dgc_cfg_sv` accepted all
  12 configs; `make sim TEST=line_trace SIM_DEBUG=0 SEED=1` on the 17-way
  region config PASS (replaced `runs/line_trace/`); `taskset -c 24-31 make
  rtl-latency RTL_LATENCY_OUT=~/claude-scratch/ee544/f-latency/run`: 12/12
  simv builds (52 s, into `build/vcs-nodebug/line_trace/`), 252/252 cases
  (142 s), rc 0; `test_rtl_latency.py` 5 OK; `make estimate-test` OK; `make
  check` OK (70 docs, 1,010 links). Finding (synthetic, this RTL's timing):
  means differ little (all seven, full budget, reads: line 5.6, region 5.8,
  dual 5.7 cycles) because hits dominate; region mode's max doubles (74 vs
  43) because one region ProbeS writes back every dirty line before the
  first GrantS. Table in `~/claude-scratch/ee544/f-latency/run/latency.md`.

- 2026-11-16 — **MGD-style dual variant (0009) in the model** (overnight D4;
  Opus, high). New fields `dual_merge` (`none|lazy`), `dual_pool_entries`,
  `dual_pool_ways` (25 fields; off values `none`, 0, 1 added to all 62 run
  configs after `region_entry`); DPI and `validate_rtl_subset` reject lazy
  and a pool. Pool: `directory` and `dual_regions` share P slots, one valid
  entry per slot, one replacement state per set; `evict_line_entry` (merge
  check, `LineMerge`/`UnmergedVictim`) and `evict_region_entry`; a split's
  own region entry is skipped (round-robin) or an error (tree-PLRU); merged
  S copies answered from the owner's region entry. New `dual_variant`
  counters (pool peak sampled at CommitAck); stale-owner mark kept through a
  merge. `compare_modes.py`: modes `dual_merge`, `dual_pool`,
  `dual_pool_merge`, key `dual_line_shares` (`dual_line<p>`), pool slot = 1 +
  max(line, dual region entry), `P` column, "Dual variant" table. New
  `configs/experiments/workloads-v2-variant.yml` (756 runs). 0009 status
  "accepted, implemented"; tests 2, 3, 6, 7, 9, 14, 15 corrected, new 16
  (`merged-s-probe`) and 17 (stale mark through merge, records in
  `replay_test.cc`, derived from the spec before running, no separate hand
  count); spec status and rule sentences in `protocol.md`,
  `configuration.md`, `metrics.md`; README "beyond 0009's wording"
  subsection removed. Checks: all 21 hand traces (26 configs) match on every
  counter, message and link. Off values: `model_baseline.sh` with
  `frozen_model_runner_postD3` vs the new runner, `compare_rtl_runs.py
  --allow-added dual_merge,dual_pool_entries,dual_pool_ways,dual_variant`:
  5,841 files, 0 value differences in the 5,643 that run (198 fail
  identically on both sides). `make model-test` rc 0 (37 groups, 9,433,419
  checks; two earlier attempts failed: a source edit during the build, two
  stale "22 fields" asserts); `make workload-test` rc 0; `make check` rc 0
  (70 docs, 1,009 links). `make model-build` then `make rtl-test` 955/955;
  `compare_rtl_runs.py` vs `reference/rtl-runs/8354660` 947 files, 0
  differences; `compare_cycles.py` 625,642 lines, 0 differ (run copied to
  `~/claude-scratch/ee544/d4/rtl-run/`). Smoke (synthetic, one seed, model
  only): read_shared and flag_queue at x1, x0.5, all 7 modes, 28/28 ran, in
  `~/claude-scratch/ee544/d4/smoke/`. Then Claude built
  `~/claude-scratch/ee544/reference/frozen_model_runner_postD4`
  (`make MODEL_BUILD_DIR=… model-build` rc 0).

- 2026-11-16 — **Tests for the sectored review's findings** (overnight D3;
  Opus, medium; tests and README only, no behavior change). `replay_test.cc`:
  `lockstep` also compares probe order (kind, agent, line, cause) after every
  record; `sectored-properties` adds region-silent with `read_grant:
  exclusive` (requires the "M, a" re-read at least once) and replays every
  test trace on `default.yml` and every line, dual and software config with
  `region_entry: sectored`, equal to coarse after every record (≥1000 runs;
  requires a dual silent run with bypass-eligible lookups).
  `coherence_model_test.cc`: two negative invariant cases; `parser_test.cc`:
  out-of-range enum; `test_compare_modes.py`: only `region_sectored` runs
  sectored (base config sectored + bypass), exact summary cell; README seq-6
  victim order fixed. Mutants (scratch copy, D2's generator): C++ 2 of 52
  survive (`cfg_field_order`, harmless; `rel_no_unregistered_error`,
  unreachable throw), Python 0 of 14; previously caught ones still caught.
  `taskset -c 24-31 make model-test` rc 0 (replay 35 groups, 3,964,293
  checks); `test_compare_modes.py` 56 OK; `make check` rc 0. Its wait loop
  `until ! pgrep -f "make model-test"` matched itself and hung about 7.5 h
  after the tests had passed; Claude killed it (08:30). Then Claude built
  `~/claude-scratch/ee544/reference/frozen_model_runner_postD3` for D4.

- 2026-11-16 — **Concurrency plan** (overnight I; Fable, high; docs only;
  launched by the 6:03 a.m. cron job): new
  `docs/plans/2026-11-16-concurrency.md` (proposed). One operation per agent
  still, a blocking directory with per-line busy state until Commit;
  transient states with message sequences and races; trace version 2 with
  dependencies (one parser); checking permitted outcomes for overlapping
  runs (exact per-record comparison kept for v1); records ordered by the
  clock edge where each cache performs its access (not 0002's acceptance
  order); three places in today's line cache RTL that break under overlap
  (release payload and ProbeData/FwdData read from the arrays until the
  handshake; holder stays M until ProbeData on a forwarded GetS); owner
  bypass: the bypass read vs revoke race is not covered by the freeze (fix
  B1, cache side) and a stale PutM of an unseen line needs one ProbeDone bit
  (B2), both recorded only; splits freeze the directory; RTL changes; SVA and
  random tests; seven steps, about 17-20 days. Sources not read this run:
  claims about the Primer, CHI, gem5, SGI Origin and HSC are labeled
  [recalled] and need checking before quoting. `make check`: 70 documents,
  1,006 links.

- 2026-11-16 — **Review of the sectored implementation: no correctness
  bug** (overnight D2; Fable, high; read-only). Evidence in
  `~/claude-scratch/ee544/d2-review/`. Fuzzers with a one-step oracle written
  from the spec (directory bits, caches, memory, read bytes, event order,
  counters, miss causes), its own invariant checker, and line equivalence:
  20,000 + 40,000 + 4,000 (R = 32, 64) seeds, 18.6M records, 0 failures.
  HEAD vs working-tree differential (line, coarse region, dual with and
  without bypass; field set to sectored outside region mode on odd seeds):
  40,000 seeds, 8.96M records, identical. Runner comparison 6,372 pairs, 0
  differences; `dgc_cfg_sv` output byte-identical for 60 configs; all 62
  configs gained exactly the one line. Mutants: C++ 52, 45 caught, 7 survive;
  Python 14, 9 caught, 5 survive. Findings (tests unless noted): (1) no run in
  line/dual/software mode with the field set (`alloc_lines_any_mode`,
  `met_sectored_any_mode` survive); (2) `compare_modes.py` forcing plain
  `region` to coarse untested; (3) summary.md "(N lines covered)" untested;
  (4) two invariant clauses lack negative tests; (5) probe order, the "M, a"
  re-read and stale `sharer_present` rest on one directed check each; (6)
  tooling: `tracking_bits` KeyError on pre-0010 region results; (7) tooling:
  `plot_results.py` omits `region_sectored` (and the bypass modes); (8)
  cleanup: an unreachable throw, untested enum range check, README seq-6
  victim order. Not reproduced: `make rtl-test` (read D1's log; no `rtl/`
  change). Timing on `random-headline`: working tree 3-6% slower than HEAD,
  not attributed (includes the counter change).

- 2026-11-16 — **Sectored region entries (0010) in the model** (overnight
  D1; Opus, high). `region_entry: coarse | sectored` (22 fields; RTL subset,
  DPI and `dgc_cfg_sv` reject `sectored`). Model: `RegionEntryFormat`,
  per-line `LineBits {mask, m}` in a valid sectored entry; demand reads the
  target line's bits as a line entry and runs the line transition (LINE
  probes, no promotion); release clears the releaser's bit and the line's M
  bit, ignores the last-line bit, frees when every mask is empty;
  replacement sends one REGION ProbeI to the union of masks in agent order;
  sectored invariants; miss causes by the line-entry rule; `bypass_eligible`
  0 when sectored. All 59 configs and 3 `tb/sim/pkg_check/` configs gain
  `region_entry: coarse`; new `configs/experiments/workloads-v2-sectored.yml`
  (540 runs) and `agents4-tiny-sectored.yml` (240 runs); `compare_modes.py`
  mode `region_sectored`, table kind `sectored_region`, raw.csv
  `lines_covered`; `run_model.py`, `cacti_estimate.py`, tests; spec sentences
  (22 fields, coarse-only wording) and 0010 status "accepted, implemented".
  Hand counts: every listed counter of the ten sectored traces, their line
  and coarse columns, traffic, test 10's 14 runs, the size tables: all match,
  no disagreement. Checks (CPUs 24-31): `replay_test sectored-properties`
  PASS, 1,950,972 checks (invariants and scoreboard every record; line
  equivalence without replacement and at R = 1, >1000 runs each);
  `make model-test` rc 0 (35 replay groups, 3,338,039 checks);
  `test_compare_modes.py` 55 OK; `make workload-test` rc 0; `make check` rc 0
  (69 documents, 984 links). Off values vs `frozen_model_runner_postA`:
  4,838 common files 0 value differences (added key `region_entry` only),
  178 runs fail identically on both sides; C2's 17 later traces checked
  separately on configs without the field: 1,003 files, 0 differences.
  `make model-build` then `make rtl-test`: 955/955; `compare_rtl_runs.py
  --allow-added region_entry` vs the reference: 947 files, 0 differences;
  `compare_cycles.py`: 625,642 lines, 0 differ (run in
  `~/claude-scratch/ee544/d1/rtl-run/`). Smoke (2 workloads, seed 1, x1 and
  x0.125, 4 modes, 16/16 OK; synthetic, one seed, not results): sectored has 0
  false invalidations; on `llm_serve_paged` it falls back towards line mode's
  coherence misses (315.6 line, 229.3 coarse, 314.4 sectored at x1),
  consistent with 0010's prediction that coarse region's lead there comes
  from promotion. Claude then fixed two stale lines (tests README "no config
  has the field"; decisions index status).

- 2026-11-15 — **0009 hand-counted traces** (overnight C2; Sonnet, high;
  spec only, never read or ran the model). 21 new
  `workloads/tests/dual-variant-*-v1.trace` (0009's 15 tests as 20 traces:
  merge-shared, merge-modified, merged-write, no-merge, merge-same-region,
  merged-release, merged-replace, merge-silent, merge-revoked, pool-regions,
  pool-lines, pool-skip, pool-cross-type, pool-sets, pool-sets-plru,
  pool-merge, pool-merge-unpublished, pool-bypass-split, pool-bypass-grant,
  pool-bypass-refused; plus `merged-s-probe`, a rule no listed test reached)
  and a "Dual variant" section at the end of `workloads/tests/README.md`
  (configs as "existing config plus fields", counters incl. `dual_variant`
  and bypass objects, per-opcode and per-link traffic). Tally script in its
  scratchpad adds up the hand lists and checks identities (Commit = lookups,
  ProbeDone = probes, MemWrite = PutM + ProbeData): no warnings. No spec
  contradiction blocked a count. Where 0009's test text omits required work
  (counts include it): test 3 has a second unmerged single-sharer victim;
  test 7 has three silent evictions and probes a two-sharer victim (the
  ownership-change path checks out; no other path found); test 2 under
  `forward` sends FwdData and ProbeData; tests 14/15 revoke and count a stale
  probe; tree_plru walks diverge from round_robin. The parser has not read
  the traces yet. `make check`: 69 documents, 977 links.

- 2026-11-15 — **`bypass_stale_probes` counter, stale-probe trace,
  `silent` bypass run** (overnight A; Opus, medium). `bypass_split_probes`
  renamed `bypass_stale_probes` and widened (Elliot's answer): split probes as
  before, plus each later non-sweep probe of a line to an owner a GetS split
  registered while it held nothing (until the owner's own demand or a ProbeI
  removes it); sweeps stay in `bypass_sweep_probes`. Metrics code only (a
  per-agent line set); no model state or behavior changed. Files:
  `model/include/dgc/metrics.hpp`, `model/src/metrics.cc`, `result.cc`,
  `model/tests/replay_test.cc` (split-write 2 → 3; new case; new property:
  under `notify` every empty non-sweep probe is counted stale),
  `model/tests/README.md`, `scripts/run_model.py`, `compare_modes.py`
  ("stale probes" column) and their tests, new
  `workloads/tests/owner-bypass-stale-probe-v1.trace` and README,
  `docs/metrics.md` (the counter's row and one bullet), 0008 rows 4 and 12,
  the review answer, and the `silent` result. Hand count = model: new trace
  `bypass_stale_probes` 2 (old 1), `empty_probe_targets` 2, 22 messages;
  only split-write changed among existing traces, as predicted. Checks
  (`taskset -c 24-31`): `make model-test` rc 0 on the third try (two failed
  with "model build inputs changed during the build" while B edited specs),
  33 groups, 1,176,772 checks; `test_model_runner.py` 21/21 (rerun after the
  same race), `test_compare_modes.py` 51 OK; `make workload-test` rc 0 (97
  OK, 2 skipped); `make check` rc 0. Off values: `model_baseline.sh` with the
  frozen `8354660` runner and the new build, 8,142 files each;
  `compare_rtl_runs.py --rename bypass_split_probes=bypass_stale_probes`: 0
  differences (118 rejected trace/config pairs identical on both sides; no
  config turns the bypass on). Bypass-on: workloads-v2 `notify` rerun vs the
  earlier `raw.csv`: only `result_path` and the counter differ; it changed in
  91 of 243 rows (bypass modes only), never decreased. `make rtl-test`:
  first try 708/955 (B's doc edits rebuilt the model mid-run; simv link
  failures), then `make model-build` and rerun: 955/955;
  `compare_rtl_runs.py` vs the reference 947 files 0 differences;
  `compare_cycles.py` 955 logs, 625,642 lines, 0 differ (run in
  `~/claude-scratch/ee544/counter-fix/rtl-run/`). `silent` run
  (`~/claude-scratch/ee544/bypass-silent/`, 243/243, table in `table.md`):
  without last-line releases, more region entries linger, so more misses
  bypass (handoff x2 bypassed lookups 56% vs 49%, net messages saved +307 vs
  +244 per 1,000 records) but stale probes (20 vs 5) and sweeps (12 vs 0)
  rise; llm_serve_paged loses under both (−34 / −264 at x2 / x0.5);
  partitioned_reuse, taskq_steal, flag_queue, read_shared equal under both.
  The wider counter matters most on llm_serve_paged (19 vs old 14 at x2, 58
  vs 38 at x0.5). Then Claude built a post-rename frozen runner
  (`~/claude-scratch/ee544/reference/frozen_model_runner_postA`).

- 2026-11-15 — **0010 hand-counted traces** (overnight C1; Sonnet, high;
  spec only, never read or ran the model). Ten new
  `workloads/tests/sectored-*-v1.trace` (unused-line, read-dirty-neighbor,
  no-promotion, unused-line-grant, releases, entry-replacement, forward,
  silent, silent-exclusive, three-sharers) and a "Sectored region" section of
  `workloads/tests/README.md` with per-record reasoning, counters, line-mode
  columns for the line-equivalence check, entry sizes (37 bits, 148 total on
  `region-default.yml`), and test 10: the twelve `region-*-v1` traces
  replayed sectored (eight change a counter; `region-last-dirty-release`
  loses its false invalidation) and `region-sets-conflict-v1` (equal to
  coarse). Three traces add records beyond 0010's lists to check data end to
  end. Cross-checked with a throwaway spec simulator (its scratchpad). It
  found three wording slips in 0010's test list; Claude fixed them in 0010
  (test 6 totals 3 and 2 with seq 3; test 8 exclusive `empty_probe_targets`
  2, since GetM probes the whole mask; test 10 sets-conflict equals coarse)
  and removed the README's now-stale "differ from 0010's wording"
  subsection. For D1: `region-silent.yml` with `read_grant: exclusive` is
  given as config text in the README (not in `configs/`). `make check`: 69
  documents, 927 links.

- 2026-11-15 — **Specs 0010 (sectored region) and 0009 (MGD-style dual
  variant)** (overnight B; Fable, high; docs only). Both accepted under the
  spec-to-code permission ("Departures from Elliot's answers / correctness
  problems: none"), sections marked "accepted, not yet implemented". New
  `docs/decisions/0010-sectored-region.md` and `0009-mgd-dual-variant.md`;
  index; `docs/protocol.md` "Sectored region entries" and "Dual variant: lazy
  merge and shared pool" (state, rules, invariants incl. 0010's "Line
  equivalence", message sequences) with pointer clauses;
  `docs/configuration.md` fields `region_entry: coarse | sectored`,
  `dual_merge` (off `none`), `dual_pool_entries` (off `0`), `dual_pool_ways`
  (off `1`), before `seed`, RTL rejects all non-off values;
  `docs/metrics.md` sectored counters and storage (`E * (1 + T'_R + R * (A +
  1))`, mode `region_sectored`), dual-variant counters and storage (modes
  `dual_merge`, `dual_pool`, `dual_pool_merge`), the fixed-split control as
  experiment key `dual_line_shares` (mode `dual_line<p>`, 50 = `dual`; at
  x0.125 the 25/75 shares leave no set, so the sweep is x2-x0.25);
  IMPROVEMENTS 42/47 status, 28 marked partly covered (dual split only); plan
  pointers. Hand traces asked for: 10 (0010), 15 (0009). Details filled
  without departing (each listed in the records). Found: with merge + bypass
  the stale-owner mark behind `bypass_stale_probes` survives a merge, so
  0009 requires it to end when the region entry holding the merged bit is
  freed or replaced (0009 implementer's work). Plan test 7 (merge under
  `silent`) needs an ownership change; reasoning, not a run. Each record's
  Consequences lists accepted sentences to adjust on implementation (e.g.
  "all 21 effective fields"). `make check`: 69 documents, 927 links; anchors
  in touched files checked, 0 bad.

- 2026-11-15 — **R3: llama2.c decode traces** (overnight H; Opus, high).
  `make llama-trace LLAMA_DIR=... LLAMA_CONFIG=...` traces 8 tokens
  (`LLAMA_STEPS`, sampler seed 7) of llama2.c with **stories260K** (not
  stories15M: decode reads every weight per token, ~0.9 records per weight
  read, so 15M would give ~13M records per token): 1,860,798 records, 57 MB,
  ~25 s; trace hash reproducible. CPU phases (Lackey): token logic, RMSnorm,
  RoPE, softmax, SwiGLU, sampling; accelerator phases (SCALE-Sim): every
  matmul and attention as per-head GEMMs (52 phases, 116 GEMMs per token).
  New `workloads/real/llama_decode.c` (includes pinned `run.c` with
  `-DTESTING`; restates `forward()` with markers; MIT notice); text matches
  stock `run.c` for seeds 7 and 123 at 32 steps. `scalesim_kernel.py`
  (strided `Operand`/`Gemm`, one SCALE-Sim run per shape), `real_trace.py`
  (`PROGRAMS` table, `DGC GEMM` marker, `--inputs` with pinned SHA-256, a
  per-GEMM check that operand lines equal the lines Lackey saw; the manifest's
  `accelerator_model` is now a `gemms` list, R2 too), `test_real_trace.py`
  (25 → 34 tests, llama end-to-end opt-in via `DGC_LLAMA_INPUTS`), README
  sections (GEMM markers, Pinned inputs, LLM decode; proposed),
  `workloads.mk` `llama-trace`, one line each in `Makefile` help and
  `README.md`. Downloads (untrusted, in `~/claude-scratch/ee544/r3/download/`,
  all MIT): `run.c` at llama2.c `350e04fe`, `stories260K.bin` (1,056,540 B),
  `tok512.bin`; hashes in the README. Checks: `test_real_trace.py` 34 OK;
  `make workload-test` (scratch build dirs) rc 0, 97 OK (2 skipped) + 34 OK,
  generator hashes pass (a first try failed with "build inputs changed during
  the build: docs/metrics.md" while B was editing; retry passed); R1/R2 trace
  sha256 unchanged; `make check` rc 0, 69 documents, 897 links (a first try
  failed on links to 0009 before B wrote it); `make model-run` in line, region
  and dual rc 0, equal to the frozen HEAD runner. Config: `workloads-small`
  with `memory_bytes: 2097152` (scratch copy; weights alone are 1,040,128 B).
  Data misses line / dual / region: 139,783 / 140,364 / 141,300;
  directory-replacement misses 0 / 2,855 / 11,808; region false-invalidated
  lines 773. About 87% are capacity misses (each token streams the model
  through 64-line caches); dual is worse than line here (2,855
  directory-replacement misses from its 32-entry region directory while
  weights stream), unlike R2. SCALE-Sim's one record per line per cycle row
  gives ~0.85 records per weight element (vs 1/16 for line-sized bursts),
  inflating records and hits, not misses. Claude added `llama_decode.c` to the
  real-trace row of `docs/README.md` "Change these together".

- 2026-11-15 — **Overnight reference RTL run** (Claude): `make rtl-test` at
  `8354660` (clean tree apart from the three local files): exit 0, 104 simv
  builds, 955 cases, 0 did not pass, 436 s; saved to
  `~/claude-scratch/ee544/reference/rtl-runs/8354660/` (`run.log` there is the
  regression's own). `compare_cycles.py` reference vs itself: 955 logs,
  625,642 cycle lines, 0 differ. `compare_results.py` is tied to the
  `20c7b8e` baseline (its 0007 transform flags the configuration field order
  of all 947 results even against itself), so Claude wrote
  `~/claude-scratch/ee544/scripts/compare_rtl_runs.py` (every base key equal
  in the new file, optional `--rename`, added keys listed): reference vs
  itself 0 differences. No RTL `result.json` carries `bypass_split_probes`.
  Frozen HEAD model runner built with `MODEL_BUILD_DIR` in scratch:
  `~/claude-scratch/ee544/reference/frozen_model_runner_8354660`.

- 2026-11-15 — **Staged for Elliot's commit** (Claude, on request): `git add
  -A`, then unstaged `docs/subagents.md`, `prompt_overnight.md` (private)
  and `results/README.md` (waits for the framing decision): 184 files, 16,890
  insertions, 772 deletions. Published docs still link to the unpublished
  `results/README.md` (as before).

- 2026-11-15 — **Counter and two MGD answers** (Elliot, chat): widen
  `bypass_split_probes` to every bypass-caused probe and rename it
  `bypass_stale_probes` (0008 "Review answers"; implementation is overnight
  task A); MGD variant merges S copies too, and the pool uses uniform slots
  with padding charged (plan "Decisions"). Then the other three MGD answers:
  type-blind victims (plus the split's skip), cause by the allocation, and a
  25/50/75 fixed-split control sweep. Sectored region (plan "Decisions"): A
  + 1 bits per line with no region state; no region-level permission; one
  REGION probe per agent on replacement; a region-mode field
  `region_entry` (not a fifth mode); sizes `workloads-v2`, `agents4-tiny`
  and one headline-size run. Spec-to-code permission for the overnight run:
  yes (a spec from these answers counts as accepted unless a correctness
  problem or departure is found). Filled into `prompt_overnight.md`.

- 2026-11-15 — **Overnight plan, part 1** (Elliot, chat): add the RTL
  latency comparison across modes (tiny presets through line, region and
  dual RTL, tabulating `latency_cycles`) after the model chain; RTL at the
  row-14 headline sizes when the RTL lock is free; a Fable (high)
  concurrency plan (`docs/plans/2026-11-16-concurrency.md`) scheduled for
  6:03 a.m. 2026-11-16 (so Elliot's token limit has likely reset). Elliot
  runs the night from a fresh session prompted by `prompt_overnight.md`
  (repository root, local only, never staged), so Claude cancelled this
  session's cron job; the new session schedules it. The model chain waits
  for the remaining spec answers and the spec-to-code permission.

- 2026-11-15 — **Bypass review findings 1 and 2 closed** (Sonnet, high):
  new hand-counted traces `owner-bypass-tag-replacement-v1` (2-way, 1-set
  tag table; `round_robin` evicts A, `tree_plru` B at seq 3; evictions 5 /
  4, grants 9 / 8, bypassed misses 5 / 6; the cache-touch case shows as one
  `bypass_unseen_releases`), `owner-bypass-revoked-regrant-v1` (no re-grant
  after the last line entry is freed) and `owner-bypass-line-release-v1`
  (a line-rule release of the owner's last line keeps the region entry);
  the three missing peak values added; wired into `replay_test.cc`. All
  five reviewer mutants now fail `bypass-traces` (scratch copy). Its own
  hand count had one slip (a link total, 14 → 12); the model was right.
  `make model-test` (33 replay groups) and `make check` pass. Claude fixed
  `model/tests/README.md` ("ten" → "thirteen" traces).

- 2026-11-15 — **Venv pinned, R2 rules accepted, review fixes started**
  (Elliot, chat; Claude): `requirements.txt` now pins every package
  installed with SCALE-Sim at its tested version (`pip install --dry-run`
  resolves); R2's rules accepted (`workloads/real/README.md` status lines);
  review finding 4 fixed in `docs/protocol.md` (region replacement with and
  without the bypass; message table lists the grant bit, revoke bit and
  sweep mask, and the last-line bit in dual with bypass; three ways an
  entry lingers through a line entry); `make check` 66 documents, 819
  links. Findings 1 and 2 (tests) and the three missing README peaks went
  to a Sonnet (high) agent; finding 3 (the counter) waits for Elliot.

- 2026-11-15 — **R2: SCALE-Sim accelerator traces and a streaming
  `TraceBuilder`** (Opus, high). `scalesim==3.0.0` (PyPI, MIT) pinned and
  installed in `.venv`, with `numpy==2.3.5` pinned (SCALE-Sim crashes on
  numpy 2.4.6 and 2.5.5; matplotlib and `test_plot_results.py` still pass);
  config: 8x8 output-stationary array, 1 KB SRAM per operand, CALC bandwidth
  mode (USER mode skipped 10 elements of A). New
  `workloads/real/scalesim_kernel.py`; `real_trace.py`, `test_real_trace.py`,
  `workloads/real/README.md` (new rules marked proposed); `dgtrace.py`
  (`TraceBuilder(out=file)` streams records; cap now 2^32; the generators
  still build in memory, since `generate.py` was outside its files) and
  `test_generators.py`; `requirements.txt`, `workloads/workloads.mk`, one
  line each in `Makefile` help and `README.md`, two passages in
  `docs/metrics.md`. Only DRAM-side traffic reaches the trace (standard for
  a scratchpad accelerator); one 4-byte READ/WRITE per line per SCALE-Sim
  cycle row (simplification: no bursts, no timing); Lackey's accesses in
  accelerator phases dropped and counted; conversion fails unless every A
  and B element is read and every C element written once. Checks, pinned:
  `test_real_trace.py` 25 OK; `make workload-test` 97 OK (2 skipped), all
  generator hashes unchanged; `make model-test` rc 0; `make check` OK.
  `gemm_pipeline 32 4`, data misses (line / dual / region): R1 9,608 /
  9,608 / 9,608; R2 2,704 / 2,704 / 2,780 (R2 has 36,116 records vs R1's
  278,796; tiled order cuts capacity misses); R2 region 613
  directory-replacement misses (its directory reaches 128 lines against a
  ~194-line footprint). Claude added `scalesim_kernel.py` to the real-trace
  row of "Change these together". Open for Elliot: the numpy downgrade and
  ~80 MB of unpinned SCALE-Sim dependencies (numba, llvmlite, pandas) in the
  shared venv; accepting the proposed R2 rules (record per line per cycle
  row, 4-byte accesses, CALC mode, 8x8 array with 1 KB SRAMs, the
  `_scalesim` pattern name). The 4M-record cap noted under R1 is gone.

- 2026-11-15 — **Owner-bypass review: nothing serious** (Fable, high;
  read-only). Evidence in `~/claude-scratch/ee544/review/`: 13,300 random
  bypass-on dual configs (2–4 agents, R 1–16, all options) with invariants
  and scoreboard every record, 0 failures; 16 unsafe mutants all caught;
  900 off-value runs equal to a HEAD build. Side effect: its one `make`
  reinstalled `.venv` because R2's `requirements.txt` was newer than
  `.venv/.installed`. Low-severity findings, not yet fixed: (1) bypass-table
  replacement and touches untested (`coherence_model.cc:243-244`, `:526`,
  `:531`): removing them passes all bypass tests; needs a 2-way-table hand
  trace under both policies; (2) two "never" rules unpinned (re-grant of a
  revoked entry `:593`; a line-rule release freeing the region entry
  `:387-400`): extend `revoked-miss` and `releases`; (3)
  `bypass_split_probes` misses a third source (a line-entry demand probing a
  stale owner: `0 W 0x1000; 1 R 0x1040; 1 W 0x1040` gives
  `empty_probe_targets` 2, `bypass_split_probes` 1), and 0008 row 4 uses it
  for the resync decision; (4) leftover text in `docs/protocol.md`
  (`:149-150` per-bit ProbeIs vs the sweep; message table `:185-188` lacks
  the grant and revoke bits and mask; `:499` lists two of three ways an
  entry lingers); (5) info: `invariants.cc:201` drops line-entry exactness
  under bypass, so a sweep ignoring its mask is caught only by hand counts.

- 2026-11-15 — **Plans for items 47 and 42** (Fable, high; docs only):
  `docs/plans/2026-11-15-mgd-dual-variant.md` (lazy merge including S
  copies, a uniform-slot shared pool `P * (2 + max(line, region entry))`,
  type-blind replacement except a split never evicts the region entry it
  splits, compatible with the bypass; separate `dual_merge` and
  `dual_pool_*` fields) and `docs/plans/2026-11-15-sectored-region.md`
  (`region_entry: coarse | sectored`, A + 1 bits per line, line-mode
  transitions per line, REGION scope only for replacement). Five open
  questions each, with recommendations. Inconsistencies found: 0005's
  storage formula adds replacement state p(L) + p(E) (622 bits) where
  `metrics.md` excludes it (616) — accepted record, fix when Elliot next
  edits 0005; IMPROVEMENTS intro said 33–46 (Claude fixed to 33–47); review
  report 7 cites segment directories loosely. `make check` 66 documents,
  818 links.

- 2026-11-15 — **Bypass RTL deferred; review started** (Elliot, chat): no
  bypass RTL yet; an independent Fable (high) review of the bypass
  implementation runs before the commit (read-only, scratch under
  `~/claude-scratch/ee544/review/`).

- 2026-11-15 — **Owner bypass implemented in the model** (Opus, high; 0008).
  Model: `config.*` (21 fields), `coherence_model.*` (bypass branch; the
  directory demand moved into its own `demand()`), `invariants.cc`,
  `metrics.*`, `result.cc`; bypass bookkeeping as non-message events; a sweep
  is a ProbeI with a `sweep` flag (header + R bits); the revoke drops the
  owner's tag when the split starts (safe only because operations are
  serialized). DPI: `validate_rtl_subset` rejects nonzero
  `owner_bypass_entries` (covers `dgc_cfg_sv` and `dgc_open`). Tests:
  `parser_test.cc`, `cfg_sv_test.cc`, `replay_test.cc` (`bypass-traces`,
  `bypass-properties`), `model.mk` (five `random-tiny` traces). Scripts:
  `run_model.py`, `compare_modes.py` and tests. Configs: off values in all 59
  `configs/` files and 3 `tb/sim/pkg_check/*.yml`; new
  `configs/experiments/workloads-v2-bypass.yml`. Specs: proposed markers
  removed and relinked, the 0008 Consequences statements fixed, plus "always
  has a set presence bit", "Dual mode ignores the bit", "The protocol has no
  such buffer" and `sharer_present`. Checks: off values 3,186 baseline
  files equal; plain dual in workloads-v2 81/81 equal to `results/`;
  `make model-test`, `make workload-test`, `make check` rc 0; `make
  rtl-test` 955/955 (first run failed 3 `pkg_check` cases before their
  configs got the fields), 0 differences in 947 results and 0 of 625,642
  cycle lines against `round3-955`; a deliberate mutation fails both new
  groups. All ten hand traces match; the README omits three peak values
  the model gives as 1 (`split-write` region peak, `upgrade` line and
  region peaks), asserted in the test with a comment. workloads-v2 with
  bypass (16 tags, 4 ways; 128 tags identical), x2: bypassed share of dual
  lookups partitioned_reuse 10%, llm_serve_paged 2%, agentic_colocate 19%,
  flag_queue 4%, read_shared 30%, handoff 49%; net messages saved per 1,000
  records +32, −15, +91, +22, +22, +244 (llm_serve_paged −238 at x0.5);
  misses vs dual +0.0–0.3% at x2, up to +5.7% at x0.5; taskq_steal saves
  nothing, embed_zipf 2–3 lookups. The owner-region bound is not reachable
  where splits revoke grants (flag_queue: all 65 grants revoked); table
  size doesn't matter, so the gap is revocation. Only `notify` ran
  (`silent` still to run). Outputs: `~/claude-scratch/ee544/bypass/`.

- 2026-11-15 — **Last open decisions settled or deferred** (Elliot, chat):
  framing deferred one to two weeks (Blocked, rewritten); 11/13 audit gaps:
  set-associative tables and more agents/forwarding already done, bigger
  presets go with the headline (Next), the live-entries time series moved to
  the new [stretch goals](stretch-goals.md) file; repository simplification:
  1 no (shared binary copy keeps exact runs), 2 and 3 yes (Next, after the
  bypass), 4 keep both checks. From now on, decision questions start with
  the number pending (Elliot).

- 2026-11-15 — **Three confirmation batches** (Elliot, chat; removed from
  Blocked, full text in git history of this file): regression safety
  (2-simulation case cap, one regression per checkout, compare pinning,
  `GROUP_TERM` wrapper, `make sim` lock; the cross-machine lock stays
  untested); Phase 3B and final-review choices (options twins, replaced
  assertions, strengthened checks, documented RTL-check limits; the
  headline-config and 0007 wording follow-ups moved to Next); the 0007
  implementation gaps (all as implemented). Also removed: the owner-bypass
  questions item (0008 accepted) and the per-run runner copy item (one
  shared copy per experiment now).

- 2026-11-15 — **Candidate 42, publishing, measurement choices** (Elliot,
  chat): sectored region entries (42) chosen, model only, after the bypass
  (IMPROVEMENTS, direction plan, Next); publish every never-committed doc
  except `HANDOFF.md`, which Claude deleted (its saved-material list moved
  to Notes; the rest was already here and in AGENTS.md); the round-3
  measurement choices confirmed and removed from Blocked, with a directed
  trace for the two property-only cases added to Next.

- 2026-11-15 — **Latency and window rules settled** (Elliot, chat): latency
  types with no records are omitted, not zero; driver gap = each issue minus
  the previous record's completion (both written into `docs/metrics.md`
  "Latency and software maintenance"; the RTL result paragraph already said
  so); a window opened before a phase change includes that phase's
  HANDOFFs: documented in `workloads/real/README.md` "Windows" (no converter
  warning).

- 2026-11-15 — **Owner-bypass hand-counted traces** (Sonnet, high; from the
  spec only, model not run): ten `workloads/tests/owner-bypass-*-v1.trace`
  (0008 tests 1-10; R = 16 reruns `sweep` with `region_lines: 16`) and a new
  "Owner bypass" section in `workloads/tests/README.md`. Key values: `grant`
  1 lookup, 4 MemReads, 3 bypassed; `sweep` 5 sweeps, the R = 16 sweep
  header 10 → 12 bytes. Notes passed to the model agent: `protocol.md`'s "a
  valid region entry always has a set presence bit" conflicts with 0008 row
  10; a peak-entries assumption in `releases`; the GetS-from-an-agent-
  already-in-the-mask row is untested by hand. `make check` rc 0 (779
  links).

- 2026-11-15 — **R1 rules accepted; latency writer and compare plans**
  (Elliot, chat): R1's rules and the `synthetic: false` manifest accepted
  (`workloads/real/README.md` status, two "proposed" words removed in
  `docs/metrics.md`); move the RTL latency field writing from the DPI into
  `model/src/result.cc` after the bypass agent finishes with `model/`
  (Next); real traces in `make compare` deferred to R4 (Next).

- 2026-11-15 — **0008 accepted; R1 handoff rules chosen** (Elliot, chat):
  0008 status accepted, not implemented (record and decisions README; the
  spec sections' "proposed" markers are folded in by the model-stage agent,
  per 0008 Consequences). R1: HANDOFFs over whole buffers; next agent only
  until a 3+-agent program needs more (`workloads/real/README.md`).

- 2026-11-15 — **R1 merged into the main checkout** (Claude): `git diff
  28a3f6b` from the worktree applied with `git apply` (clean, no conflicts
  with the shared-binary and latency edits), and the six source files of
  `workloads/real/` copied (no `__pycache__`). Claude added `dgc_dpi.cc` to
  the Result JSON row of "Change these together". Checks, pinned: `make
  model-test` rc 0, `make workload-test` rc 0 (includes
  `test_real_trace.py`), `make check` 63 documents, 755 links, rc 0, `make
  real-trace REAL_TRACE_DIR=~/claude-scratch/ee544/r1/merge-check` rc 0. The
  worktree is still on disk.

- 2026-11-15 — **RTL latency fields** (Opus, medium): the `rtl` object of
  RTL results ends with `latency_cycles` (count, sum, max per operation
  type), `trace_cycles`, and `driver_gap_cycles` (next issue minus this
  completion, so trace = latency sums + gaps). Edges come from the existing
  watchdog clock count (no new process, so seeded timing is unchanged): issue
  at the `op_req` handshake, completion at the `op_done` handshake, passed
  through a new DPI call `dgc_cycles` that rejects out-of-order or missing
  edges; the DPI inserts the fields into the result text. Types with no
  records and gaps of a one-record trace are omitted, not zero. Files:
  `docs/metrics.md` (status and RTL result paragraph), `tb/dpi/dgc_dpi.{hpp,cc}`,
  `dgc_dpi_pkg.sv`, `dgc_dpi_test.cc`, `tb/dpi/README.md`,
  `tb/sim/line_trace/line_trace_tb.sv`, `tb/sim/README.md`,
  `scripts/test_rtl_test.py`. Checks: `make model-dpi-test` 16 groups;
  `make sim TEST=line_trace SEED=1` PASS; `make rtl-test` 955/955;
  `compare_results.py` 0 differences in 947 results with the new fields
  removed; `compare_cycles.py` 0 of 625,642 cycle lines differ; `make
  sv-lint`, `make sv-format-check`, `make check`, `make model-test` pass.
  Open for Elliot: move the field writing into `model/src/result.cc`;
  omit-vs-zero reading; the driver-gap definition (a constant 2 cycles in
  the SEED=1 run, so it measures the driver); `docs/decisions/0004` still
  calls RTL latency a draft (accepted record, left unedited).

- 2026-11-15 — **0008 question 17 and the MGD variant** (Elliot, chat): a
  REGION ProbeI alone implies the tag drop (0008 "Review answers"); MGD-style
  dual variant added as IMPROVEMENTS item 47 (item 16 now "Do, model only,
  as part of 47"), in the direction plan's Order and in Next.

- 2026-11-15 — **R1 real-trace path built** (Opus, high; worktree
  `.claude/worktrees/agent-a6078cbe6bf4076e3`, branch
  `worktree-agent-a6078cbe6bf4076e3`, reset from origin/main 20468a3 to
  28a3f6b; not yet merged into the main checkout). `make real-trace` builds
  `workloads/real/gemm_pipeline.c`, traces it under Valgrind Lackey through a
  pipe, writes a trace (via `dgtrace.TraceBuilder`) and a `synthetic: false`
  manifest that `run_model.py` accepts; markers via `VALGRIND_PRINTF` (`DGC
  BUF/PHASE/WINDOW/END`); page-offset-preserving placement; HANDOFFs over
  whole written shared buffers to the next phase's agent; accesses outside
  declared buffers dropped and counted. Proposed rules in `docs/metrics.md`
  (`synthetic` boolean; `false` needs `program` and `tracer`) and
  `workloads/real/README.md`. Changed: `Makefile`, `README.md`,
  `docs/README.md`, `docs/metrics.md`, `mk/env.mk`, `model/model.mk`,
  `scripts/run_model.py`, `scripts/test_model_runner.py`,
  `workloads/generators/README.md`, `workloads/workloads.mk`. Checks:
  `test_real_trace.py` 15 OK; `make model-test`, `make workload-test` rc 0
  (needed a linked `.venv` with `requirements.txt` mtime reset, and
  `workloads/data` linked during the run); `make check` only the worktree's
  28 missing-link errors (untracked docs); `make real-trace` (32 4) about 2 s,
  byte-identical on repeat. Four modes on `workloads-small`: 9,608 data
  misses in each, about 94% capacity (the kernel walks B by column); region
  30 coherence + 117 false-invalidation, 87 directory-replacement; line,
  dual, software 186 coherence-caused. Negative control: without HANDOFFs
  software mode fails the scoreboard, line passes. Open: `compare_modes.py`
  hardcodes `synthetic: True`; whole-buffer vs written-lines HANDOFFs;
  next-agent-only handoff fails at 3+ agents; `TraceBuilder` holds the whole
  trace (4M-record cap, matters for R3); a `WINDOW BEGIN` before a phase
  change includes the previous phase's HANDOFFs; acceptance of the proposed
  rules. Outputs in `~/claude-scratch/ee544/r1/`. Merge after the latency
  agent finishes (both touch `docs/metrics.md`; R1 and the shared binary
  both touch `scripts/run_model.py`).

- 2026-11-15 — **0008 open questions answered** (Elliot, chat; recorded in
  0008 "Review answers"): narrowed last-line rule accepted; sweep sent even
  when fully masked; the three small defaults accepted without objection.
  Pending: implicit tag drop on a REGION ProbeI vs an explicit revoke bit.

- 2026-11-15 — **Round-3 compare choices all settled** (Elliot, chat;
  removed from Blocked): (13) no set-overflow column (placement is fixed:
  `Layout.packed_shift`); (14) `shared_grant` permission misses stay out of
  coherence-caused (only another agent's activity counts); (15) a budget
  too small for one set still stops the whole experiment (revisit when the
  agent count grows). With 10-12 and the shared binary, every round-3
  compare choice is decided.

- 2026-11-15 — **Owner-bypass spec written** (Opus, medium; docs only):
  `docs/decisions/0008-owner-bypass.md` (proposed; 13 decision rows, tests
  1-10 with an R = 16 sweep case and a same-region last-line victim case)
  and its `docs/decisions/README.md` entry; proposed sections "Owner bypass"
  in `protocol.md`, "Owner bypass fields" in `configuration.md`, "Owner
  bypass counters" and "Owner bypass storage" in `metrics.md`; accepted
  sentences that become false with bypass on are listed in 0008's
  Consequences, not edited. Sweep: a granted victim has a zero mask (no
  line-table search), a revoked one needs R searches; victims in state
  none keep today's LINE probes; sweep header bytes ceil((70 + 2 *
  ceil(log2(A+2)) + R) / 8). Pinned: the bypass tag check comes after the
  victim's release; "last-line release frees the entry" narrowed to
  releases no line entry tracks. `make check` 62 documents, 742 links, rc 0.
  Open questions for Elliot: the narrowing; state-none entries ignoring the
  last-line bit; a REGION ProbeI implying a tag drop (no revoke bit on
  sweeps); sending the sweep when every line is masked (written: always);
  result field position (after `clean_eviction`, 21 fields);
  `bypass_revocations.region_replacement` counting granted victims only.

- 2026-11-15 — **Experiment-scope decisions and grant sensitivity check**
  (Elliot, chat; Claude ran the check). (10) keep 4-way directory tables in
  the plru base, stated in the report; (11) exclusive grant stays the
  headline, a shared-grant run was checked once; (12) no 5-agent run now;
  Elliot plans many more agents later. Check: `workloads-v2` with
  `read_grants: [shared]` (scratch copy of the experiment, not in
  `configs/`): `taskset -c 24-31 nice -n 10 make compare
  COMPARE_EXPERIMENT=~/claude-scratch/ee544/grant-check/workloads-v2-shared.yml
  COMPARE_WORK_ROOT=... COMPARE_RESULTS_ROOT=~/claude-scratch/ee544/grant-check/results
  COMPARE_JOBS=2`: 432/432 in 45 s. Against the exclusive results (total
  data + permission misses per 1,000 records, seed median): smallest
  sufficient budgets identical except `taskq_steal` dual (x0.5 → x1); the
  mode order unchanged except where line loses to dual under shared
  (`partitioned_reuse` and `-mixed` line 81 → 93 at x2, 490 → 935 at x0.25,
  from upgrade permission misses; dual 81 either way, since its region
  entries grant M). Every other cell within about 4%.

- 2026-11-15 — **More decisions** (Elliot, chat): owner bypass link class
  = existing memory links; `owner_region_lookups` accepted (`docs/metrics.md`
  status line updated); old `runs/compare/` (9.5 GB) deleted by Claude
  (`rm -rf runs/compare`; nothing was running against it).

- 2026-11-15 — **Elliot's decisions** (chat): (1) project framing: not
  changed yet (the re-evaluation framing stays a proposal; `results/README.md`
  is written in it, uncommitted); (2) owner bypass: build it, model only (RTL
  and the recently-split filter deferred); its design questions still to
  answer before the spec; (3) RTL latency rules in `docs/metrics.md`
  "Latency and software maintenance": accepted; status line updated
  (accepted, not implemented).

- 2026-11-15 — **Shared compare binary done** (Sonnet, medium):
  `run_model.py --shared-binary` runs a binary in place after the same
  hash check (default unchanged); `compare_modes.py` copies it once to
  `<work>/<experiment>/model_runner` and passes the flag; new
  `test_shared_binary_is_run_in_place`; `scripts/README.md` two lines.
  Claude added one sentence to `docs/metrics.md` run details. Checks
  (pinned, `COMPARE_JOBS=4`): `make model-runner-test` 20 OK, `make
  model-test` 95 OK (2 skipped); `make compare` mode-compare-tiny (84 runs)
  and agents4-tiny (195): work dirs 733 MB → 19 MB and 28 MB; `summary.csv`
  byte-identical to the baseline and to committed `results/agents4-tiny/`;
  `raw.csv` differs only in `result_path`. Old 9.5 GB `runs/compare/` left
  for Elliot.

- 2026-11-15 — **`results/README.md` rewritten** (Sonnet, high): terms,
  file and column tables, regeneration commands, per-experiment findings
  (experiment, grant, budget and seed median for each number; all eight
  cross-checked workloads matched, `partitioned_reuse-small-mixed` added),
  limitations, candidates 39-43 (recommends: 39 build, 40 only on churn,
  42 as the cheap baseline, 41 hold, 43 no evidence: `empty_probe_targets`
  0 everywhere under `notify`). Notes: in `flag_queue` and `handoff` the
  rise of coherence-caused misses at small budgets is relabeling (own
  replacement → directory replacement, lookups flat); region beating line
  on `llm_serve_paged` is unexplained; `make plots` on mode-compare fails
  (needs `--read-grant`). Its `make check` failed only on links inside the
  R1 agent's worktree under `.claude/worktrees/`; Claude added `.claude` to
  `SKIP` in `scripts/check_docs.py`: `make check` 61 documents, 720 links,
  rc 0.

- 2026-11-15 — **Round 3 committed** (Elliot): 28a3f6b on `elliot/dev`,
  pushed; `main` is still at 635baf9. Worktrees can now start from round 3.

- 2026-11-15 — **Round 3 staged for commit** (Claude, Elliot's request):
  64 files (3,437 insertions, 152 deletions) staged by name: source and
  tests (model, scripts, generators, 11 presets, 5 `miss-causes-*` traces,
  `Makefile`, `requirements.txt`), the five experiment and workload
  configs, and the 15 previously committed Markdown files that changed.
  Not staged: `results/` (CSVs, plots, summaries), never-committed
  Markdown (`AGENTS.md`, `CLAUDE.md`, `HANDOFF.md`, `IMPROVEMENTS.md`,
  `docs/tasks.md`, `docs/task-log/`, `docs/plans/`, `docs/proposal.md`,
  `results/README.md`). Then `docs/README.md` "Change these together":
  the model-only counter row now lists the `Event` fields it reads
  (`found_entry`, `found_region_owner`, `found_region_present`) in
  `coherence_model.hpp`/`.cc`; restaged; `make check` rc 0. Still open:
  the `docs/metrics.md` status line for `owner_region_lookups`.

- 2026-11-15 — **Leftover shell stopped** (Claude): the fix agent left a
  wait loop (`until ! pgrep -f ".../round3/fix/build" ...; do sleep 3`)
  that matched its own command line and never ended; killed (pid 2404757).
  Nothing else of ours is running.

- 2026-11-15 — **Final RTL regression for round 3** (Claude): `make
  rtl-test` 955 of 955 passed, 657 s. RTL baseline 369 results 0
  differences; the 850 earlier logs (588,598 record-cycle lines) identical
  to the saved 850-case run. The 105 new cases now replay the re-placed
  tiny presets. Saved to `~/claude-scratch/ee544/reference/rtl-runs/round3-955/`.

- 2026-11-15 — **Round 3 results into `results/`** (Claude; `make compare
  COMPARE_JOBS=4`, pinned): `mode-compare` 324/324 (73 s; every old
  raw.csv column identical to the committed results, 15 new columns),
  `workloads-v2` 432/432 (64 s), `agents4-tiny` 195/195 (26 s); `make plots`
  for workloads-v2 and agents4-tiny (5 figures each in
  `results/<experiment>/plots/`). `runs/compare/` is 9.5 GB (binary copy per
  run). workloads-v2 headline (exclusive grant, median of 3 seeds;
  coherence-caused misses per 1,000 records at x2 for line / region / dual;
  smallest sufficient budget; dual owner-region share at x2):
  partitioned_reuse 68 / 77.5 / 68, x1 / x0.25 / x0.5, 10%;
  llm_serve_paged 303 / 227 / 303, x1 / x0.25 / x1, 4%; agentic_colocate
  85 / 85 / 85, x1 / x0.5 / x1, 19%; taskq_steal 115 / 108 / 115, x0.5 /
  x0.125 / x0.5, 0.6%; embed_zipf 42 / 51 / 42, x1 / x0.25 / x2, 9%;
  flag_queue 7.6 / 11.4 / 7.6, x1 / x0.5 / x2, 34%; read_shared 3.7 / 9.2 /
  3.7, x0.5 / x0.125 / x1, 30%; handoff 0 / 0 / 0, x2 / x0.5 / x2, 60%.
  So: region needs the least storage but costs more coherence misses on
  four of nine workloads (fewer on llm_serve_paged and taskq_steal); dual
  matches line's misses and needs half of line's storage on
  partitioned_reuse; the owner-region share passes the 10% bypass
  threshold on five of nine. `results/README.md` findings not yet
  rewritten. Full RTL regression running.

- 2026-11-15 — **`owner_region_lookups` added** (fix agent addendum). Dual
  GetS and GetM lookups that find no line entry and the requester's own
  region entry, whatever the presence bit (no allocations, no Upgrades);
  0 in other modes; defined in `docs/metrics.md` "Owner-region lookups" as
  the input to the owner-bypass bound under conservative presence, not an
  upper bound of today's protocol. Strict `bypass_eligible_lookups`
  unchanged (dual = owner-region and presence bit set). Summary columns
  `owner_region_lookups_per_1k_*` and `owner_region_share_*` (the 10%
  build-decision input), a summary.md column. Hand rows: miss-causes-dual
  3, miss-causes-exclusive (dual) 1, dual-region-evict 2, upgrade on
  dual-permission 1, silent-then-write 1. Old counters 3,658/3,658 equal;
  `make model-test`, `make workload-test`, `make check` rc 0. Open: the
  metrics.md status line doesn't yet list this counter as accepted
  (Elliot's call).

- 2026-11-15 — **Handoff written; warm-up decided** (Elliot is moving to a
  new chat). `HANDOFF.md` in the repo root: state, pending items, next
  steps, what to ask Elliot, rules, saved material. Elliot chose prefix
  subtraction for warm-up in real traces (item 31 not needed for now).
  Copied (not moved, so running agents keep their paths) to
  `~/claude-scratch/ee544/`: reference runs (`baseline/`, three saved RTL
  runs), comparison scripts (`compare_results.py`, `compare_cycles.py`,
  `model_baseline.sh` with the fixed glob), round-3 briefs and reports,
  the novelty research, the docs audit, the Valgrind and aliasing spikes
  (322 MB). Elliot reviews the owner-bypass plan in another chat.

- 2026-11-15 — **Unit test for `Layout.packed_shift`** (Claude):
  `LayoutTest.test_packed_shift` in `workloads/generators/test_generators.py`
  checks the first buffer takes the seeded shift and the next starts in the
  next 4 KB block at the previous buffer's end offset. `LayoutTest`: 2
  tests OK.

- 2026-11-15 — **Set aliasing removed** (Opus, high; Elliot's option (a)).
  New `Layout.packed_shift` in `dgtrace.py`: the first buffer gets a seeded
  start of 0-63 lines, every later buffer starts on the next 4 KB block at
  the offset where the previous one ended, so buffers cover the sets as
  evenly as one packed allocation (the KV pool stays block-aligned; in
  `partitioned_reuse-small-mixed` the first shared line lands on an odd
  line so its region always mixes). One seeded offset per buffer was
  simulated first and still overflowed a 32-set table in 30% of seeds.
  Directory-replacement misses per 1,000 records: `partitioned_reuse`
  line x1 49.5 → 0, region x0.25 140 → 0; `llm_serve_paged` region x0.25
  86 → 1.2; `agentic_colocate` line x0.5 203 → 48; a few cells below the
  working set moved slightly either way. Validity: 1,540 + 300 replays, 0
  failures (software mode both handoff scopes, all hardware configs and
  the options twins). Five generators at VERSION 2, `max_shift_lines`
  removed, 11 hashes repinned, nothing else changed; generator tests 94 OK
  (slow ones too). Claude fixed the stale seed paragraph in the generators
  README. Needs: a unit test for `packed_shift`, the RTL regression rerun
  (the five tiny traces changed), and the workloads-v2 rerun.

- 2026-11-15 — **Round 3 review fixes done** (Opus, high; findings 1, 2,
  4, 6, 7). (1) S fills are classified at the GetS: with `read_grant:
  shared` every S fill stays `shared_grant` (the reader's own grant
  choice); with `exclusive`, an S grant means something forced it: new
  causes `sharer_present` (another agent holds or is registered for the
  line) and `region_sharer` (other agents only in the region mask, the
  false-sharing side), both coherence-caused; one exclusive case stays
  `shared_grant` (a region S entry naming only the requester). So
  coherence-caused counts are not comparable across the two grants.
  (2) Dual bypass-eligible only when the presence bit is already set (no
  state change in any mode); consequence: 0 on every `notify` dual run
  (981/981), nonzero only under `silent` (Claude asked for a second
  counter, below). (6) New hand-derived traces
  `miss-causes-exclusive-v1` (line, region and dual exclusive configs) and
  `miss-causes-region-exclusive-v1`; model matched first time; property
  checks extended; existing hand values changed only for dual bypass
  (miss-causes-dual 3 → 0, dual-region-evict 2 → 0, upgrade on
  dual-permission 1 → 0, each derived by hand), plus new keys at 0 in two
  JSON tests. (7) `found_entry` comment corrected. (5)
  `compare_modes.py`: a missing budget or short seed count gives no answer
  (new `smallest_sufficient_incomplete` column); summary.md cells show each
  mode's largest-budget value and line's; software ratio labeled "data
  misses only"; 48 tests OK. Old counters equal on 3,658/3,658 runs against
  both earlier runners and the 20c7b8e baseline. `make model-test`, `make
  workload-test`, `make check` rc 0 (two earlier runs failed only on the
  hashes the alias agent was repinning). Earlier round-3 results are now
  stale (dual bypass share, coherence-caused medians, summary format).
  Follow-ups for Claude: `results/README.md` file table (new column and
  causes), `docs/README.md` "Change these together" (new Event fields).

- 2026-11-15 — **Owner-bypass design plan written** (Opus, high; docs
  only): `docs/plans/2026-11-15-owner-bypass.md`, status "draft for
  Elliot's review". Owner bypass (item 39): a per-agent exact table of
  region tags; a 2-bit grant state per dual region entry; grants only when
  "Neither" allocates a region entry, bypass is on, the filter says no
  recent split, and no line entry exists for any of the region's lines;
  bypassed data misses read memory directly and install M clean (no
  permission misses or Upgrades); granted or revoked entries are kept until
  evicted, unseen releases accepted; a split starts the line entry M with
  the owner and its probe revokes; eviction probes the owner per region
  line. Registration becomes covering under bypass. Recently-split filter
  (item 40): two-bank Bloom filter, one hash, aged; a hit allocates a line
  entry instead of a region entry and withholds grants; its bits count in
  `tracking_bits`. Four new dual-only config fields (0 = off, RTL rejects
  nonzero); counters in a `bypass` object under `model_only_counters`; 11
  hand-counted traces; effort: specs 0.5 day, model 1-1.5 + filter 0.5 +
  compare 0.5 days, RTL 4-5 days. It found that the fix agent's narrower
  dual bypass rule counts 0 under `notify` (a set presence bit means the
  owner still holds the line), so Claude asked the fix agent to keep the
  strict counter and add an `owner_region_lookups` counter for the bypass
  bound. Open questions under Blocked.

- 2026-11-15 — **Real-workload route chosen** (Elliot). Items 22 and 24
  marked chosen in `IMPROVEMENTS.md`; the direction plan's step 3 now holds
  R1 (Lackey converter in `workloads/real/`), R2 (SCALE-Sim accelerator
  dataflow), R3 (tiny LLM decode with llama2.c), R4 (experiments), and the
  window-sampling method for large programs (prefix-subtraction warm-up,
  several windows, touched-line rebasing). Warm-up: prefix subtraction
  (Elliot, 2026-11-15); item 31 not needed for now.

- 2026-11-15 — **Valgrind spike (item 22) done: feasible** (Sonnet,
  scratchpad `par/valgrind/` only, about 16 MB). A C program (CPU fills A
  and B, a GEMM "kernel" computes C, the CPU reads C; phases marked by
  stores to two marker variables) traced with Lackey, converted by a
  ~150-line prototype (drops instruction fetches and non-buffer accesses,
  rebases buffers region-aligned, M → READ then WRITE, splits unaligned and
  line-crossing accesses, HANDOFFs over the shared lines each phase wrote,
  write values from a hash since Lackey has none, a manifest labeled "real
  program, CPU-executed kernel", `synthetic: false`). The 286,728-record
  trace replays in line, region, dual and software mode on
  `workloads-small` and `default` configs; stripping its HANDOFFs makes
  software mode fail with a stale read, as it should. Lackey runs at about
  3M log lines/s (78% instruction fetches); the model replays about 45K
  records/s, which bounds trace length. Limits: no data values, no thread
  IDs, the "accelerator" is a CPU loop (item 24 would add real accelerator
  streams); `run_model.py` accepts only `synthetic: true` manifests today.
  Proposal: `workloads/real/` with programs, the converter, tests (golden
  log, splitting, rebasing, HANDOFF ranges, replay in all modes, the
  negative control), `make real-trace`, a sampling option, and clear
  labels. Not adopted yet (item 22 stays Elliot's choice). Its folder joins
  the list to move to `~/claude-scratch/ee544/`.

- 2026-11-15 — **Plots script done** (Sonnet). `scripts/plot_results.py`
  and `make plots PLOT_RESULTS=results/<experiment>` (PNGs, optional SVG,
  into `<results>/plots/`): coherence-caused misses vs budget per workload
  (log2 axis, seed min-max bands, software as a dashed reference),
  smallest sufficient budget, miss causes at one budget (default 1x),
  bypass-eligible share (upper bound), and tracking bits per mode. Columns
  looked up by name, clear errors when missing; one colorblind-safe color
  per mode. `requirements.txt` gains `matplotlib==3.9.2` (its own
  dependencies unpinned, as with PyYAML today); `make venv` reinstalled
  after removing `.venv/.installed`. `scripts/test_plot_results.py` 5 tests
  OK, added to `make model-test`; `make check` passes; README and
  scripts/README rows. Claude viewed `misses-vs-budget.png` from the
  pre-fix workloads-v2 scratch results: readable, shapes as expected.

- 2026-11-15 — **Scratch off `/tmp`** (Elliot approved). `/tmp` is a 32 GB
  tmpfs held in RAM on a ~62 GB shared machine, and the session scratchpad
  had reached 19 GB of it. Created `~/claude-scratch/ee544/` (NFS, 17 TB
  free); `AGENTS.md` gains the rule; the move of existing reference runs
  waits for the running agents (see Now). The harness scratchpad location
  itself was not changed (not yet checked which Claude Code setting
  controls it).

- 2026-11-15 — **Four parallel tasks started** (Elliot chose all four;
  shared rules in scratchpad `par/rules.md`: own files only, no RTL, no
  model build from the repo, a frozen round-3 runner `round3/runner-r3/`,
  pinned to CPUs 24-31, `/tmp` checked, big files on NFS):
  - *alias* (Opus, high): option (a) of the aliasing decision, so Elliot's
    Blocked item is taken; seeded non-aligned buffer placement in the five
    new generators, repinned hashes, before/after set occupancy and
    directory-replacement misses. The set-overflow column waits until the
    fix agent is out of `compare_modes.py`.
  - *plots* (Sonnet): `scripts/plot_results.py` and its tests, matplotlib
    pinned in `requirements.txt`, `make plots`.
  - *design* (Opus, high): `docs/plans/2026-11-15-owner-bypass.md`, a
    plan for items 39-40 for Elliot's review; docs only.
  - *valgrind* (Sonnet): a feasibility spike for item 22 in the
    scratchpad only.
  Claude told the fix agent about the overlap (generator tests may fail
  while alias works).

- 2026-11-15 — **Review fixes 5 and 8** (Claude). `tb/sim/README.md`:
  options header 292 → 337 cases, and the exclusive and options paragraphs
  now say "seven older" presets, with the five newer ones counted in their
  own bullet; `rtl_test.py` docstring names the five new presets.
  Generators README and the `partitioned_reuse-small` and
  `agentic_colocate-small` preset comments: budgets described as 1x and
  0.5x (128 and 64 line entries), `workloads-v2` on the plru base from 2x
  to 0.125x, and 25-26 regions touched (was 24). Comments only, so trace
  hashes don't change. `test_rtl_test.py` 58 OK; `make check` passes. Fix
  agent (findings 1, 2, 4, 6, 7, the summary label) started: Opus, high,
  brief scratchpad `round3/prompt-fix.md`.

- 2026-11-15 — **Round 3 review reported** (Opus, high, read-only; no
  files edited, its compare work dir deleted, `/tmp` 3.6 → 3.8 GB).
  Verified: a hand recount of `miss-causes-region-v1` matches the README and
  tests; the code matches the cause definitions; the counters stay out of
  the DPI and RTL JSON; the core change is 3 lines that record lookup
  facts (2,966 of 3,068 pairs identical to the pre-round runner apart from
  the new object, 102 identical errors; 600/600 against 20c7b8e); the
  workloads report's numbers reproduce; both handoff scopes replay; the
  compare regression holds; 955 cases, 105 new. Findings: (1) with
  `read_grant: exclusive`, an S grant happens only because another agent
  is registered, yet `shared_grant` is excluded from coherence-caused
  misses, which changes headline ratios (e.g. `partitioned_reuse`
  software/line 1.39 → 0.86, `taskq_steal` region vs line flips); (2) dual
  bypass-eligible lookups set a presence bit that splits rely on, so the
  bound needs a stated assumption or a narrower rule; (3) the 4-way tables
  of the plru base alias against 4096-B-aligned buffers and hit line tables
  hardest (part of `partitioned_reuse`'s line x1 misses are alignment
  artifacts); (4) the smallest-sufficient rule walks over missing budgets;
  (5) stale RTL counts in `tb/sim/README.md` and the `rtl_test.py`
  docstring; (6) no miss-cause hand test on exclusive configs, and none of
  a GetS finding an S region entry without the requester; (7) a wrong
  comment on `found_entry`; (8) small doc and label issues. Fixes: 1, 2,
  4, 6, 7 and the summary label to a fix agent; 5 and 8 by Claude; 3 under
  Blocked for Elliot.

- 2026-11-15 — **Full RTL regression with the new presets** (Claude): `make
  rtl-test` 955 of 955 passed, 801 s wall (simvs rebuilt after the model
  changes; the review agent ran alongside on the same 8 CPUs). RTL baseline
  369 results 0 differences; the 850 earlier logs (588,598 record-cycle
  lines) identical to `regress-fix/rtl-after/`. So the model-only counters
  changed nothing in the RTL comparison, and the 105 new preset cases pass
  in all three modes, with the exclusive grant and with the options.
  `/tmp` 13%.

- 2026-11-15 — **Round 3 review and regression started.** Independent
  review (Opus, high, read-only; brief scratchpad `round3/prompt-review.md`;
  tiny compare runs only, work dir on NFS, `/tmp` checked before and after)
  and the full `make rtl-test` (955 cases) at the same time, both pinned to
  CPUs 24-31.

- 2026-11-15 — **Round 3: compare done** (Opus, high; report saved to
  scratchpad `round3/report-compare.md`). `make compare` now: budget L =
  factor × the total cached lines of all agents (any agent count and cache
  sizes; old factors 2/1 became 1/0.5, so mode-compare's 324 runs and its
  summary columns are unchanged); fractional factors; a "smallest
  sufficient budget" per workload and mode (MGD's method, threshold
  `sufficient_threshold`, default 5%); the software column (one run per
  workload and seed, ratios to line mode); miss causes, coherence-caused
  misses and bypass-eligible lookups in the summaries. Rules in
  `docs/metrics.md` ("Storage budgets", "Comparison summaries"). New
  `configs/workloads/workloads-small-plru.yml`, experiments
  `workloads-v2.yml` (432 runs, 9.3 s) and `agents4-tiny.yml` (195 runs,
  3.2 s). `test_compare_modes.py` 43 tests OK (4 existing changed: budget
  factors, two rejection cases, fake data); `make model-test`, `make check`
  pass. Incident: its scratch work dirs filled the shared `/tmp` to 100%
  once (one run died with ENOSPC); it deleted them. Claude then deleted
  15.7 GB of old build and work dirs from the session scratchpad (reference
  runs kept): `/tmp` 61% → 12%. Each compare run saves a copy of the model
  binary (`runs/compare/` is 3.5 GB). Decisions under Blocked.
- 2026-11-15 — **New tiny presets in the RTL regression** (Claude). The five
  round-3 tiny presets join `PRESET_RUNS` on `default.yml`,
  `region-default.yml` and `dual-default.yml` (seeds 1-3), and through the
  existing loops on the three exclusive configs and the nine options configs
  (seed 1): 21 cases each, 955 in all. `test_rtl_test.py` checks the 105 new
  names and that the 850 earlier ones keep their order (digest unchanged);
  58 tests OK. `tb/sim/README.md` and the `rtl_test.py` docstring updated.
  Also the three audit fixes held for the compare agent: `docs/metrics.md`
  (coefficients are labeled assumptions, not "no defaults"),
  `configs/README.md` (`workloads-headline.yml` is exclusive),
  `results/README.md` (summary files lack traffic bytes; `raw.csv` has
  them). `make check` passes. Full regression not yet run.

- 2026-11-15 — **CLAUDE.md added; AGENTS.md updated** (Elliot approved).
  New `CLAUDE.md` containing only `@AGENTS.md` (Claude Code's import), so
  every Claude Code session loads the rules; `AGENTS.md` now says Codex
  reads it directly and Claude Code through `CLAUDE.md`. Also in
  `AGENTS.md`: the Git rule no longer says "which docs go on GitHub is
  still undecided" (Elliot decides; `CLAUDE.md` named among the Markdown
  files not to stage); the `-lstdc++fs` note dropped (nothing uses
  `<filesystem>`); two approval dates removed from rule text. `make check`
  passes.

- 2026-11-15 — **Docs audit fixes, first part** (Claude, from the Sonnet
  audit in scratchpad `docaudit/report.md`: 6 wrong, 16 stale, 4 missing).
  Fixed: `docs/decisions/README.md` (0007 is implemented, not "not yet in
  the specs or code"); Status lines of 0001, 0002 and 0004 (details
  accepted later, not "remain proposed"); `model/tests/README.md` (twelve
  region traces; two missing replay groups); `README.md` (eleven more
  generators; `coherence_model.cc` runs all four modes); generators README
  (`structure_handoffs` 1 only in the five new patterns); `docs/README.md`
  (IMPROVEMENTS.md and results/README.md in the map and in "Where
  information goes"; a "Model-only counter" row in "Change these
  together"); `IMPROVEMENTS.md` rule 1 (RTL built for 2 to 16 agents);
  typos in `protocol.md` and `tb/sim/README.md`. `docs/tasks.md`: Now's
  realism entry rewritten to current state; it, Now's ten finished items,
  the two finished Later items, and five resolved Blocked items moved
  verbatim to `docs/task-log/2026-11-06-to-2026-11-15.md`; the publishing
  bullet lists what is still unpublished; the Next latency line corrected.
  Left for after round 3 (files the compare agent may edit):
  `docs/metrics.md` default coefficients, `configs/README.md` grant note,
  `results/README.md` traffic-bytes limit. Elliot's call: `AGENTS.md` (the
  GitHub docs rule, the `-lstdc++fs` note, approval dates, whether Claude
  Code reads AGENTS.md without a CLAUDE.md). Backup of tasks.md before
  this: scratchpad `docaudit/tasks-before-cleanup.md`.

- 2026-11-15 — **Workloads agent stopped** after a late message from Claude
  resumed it: it began a re-check under its scratch dir only, stopped it
  when told, touched nothing in the repository; its scratch compare
  folders are gone, its reported numbers stand. Claude checked: no process
  of it left.

- 2026-11-15 — **Round 3: workloads done** (Opus, high; Claude saved the
  report to scratchpad `round3/report-workloads.md`). Five generators, each
  with tiny and small presets: `partitioned_reuse` (private shards at 0.69
  of the cache, 40 passes, 8 shared lines; plus `-small-mixed`),
  `llm_serve_paged` (16 paged KV blocks, CPU-run sequences, migration),
  `agentic_colocate` (accelerator decode beside a CPU index scan with tool
  calls), `taskq_steal` (fetch-add claim counter, 8 descriptors), and
  `embed_zipf` (Zipf 1.3 over a 128-line table, CPU hot-row updates).
  Software handoffs: preset parameter `structure_handoffs: 0|1`, every new
  preset uses 1 (whole structures); both scopes give identical READ and
  WRITE records. Coherence now matters: own-cache replacement is 0-23% of
  lookups (was 81-97%); line mode at half budget does 4.1x the lookups on
  `partitioned_reuse` while dual holds; `taskq_steal` misses are all
  coherence. Seeds vary addresses or order in all five. 216/216 runs in the
  2-agent compare geometry; tiny presets valid at 2-5 agents in all four
  modes; every workload has a software column. Existing generators'
  pinned hashes unchanged. Checks: generator tests 94 OK (2 slow skipped,
  both pass with `DGC_WORKLOAD_SLOW=1`), `make workload-test`, `make
  check`. Recommendations: replace `bulk_shared`, `sparse_gather` and
  `llm_decode` in the comparison with `partitioned_reuse`, `embed_zipf`
  and `llm_serve_paged`; use `tree_plru` caches for the comparison base;
  add the tiny presets to `make rtl-test`. Claude passed these to the
  compare agent (new base `configs/workloads/workloads-small-plru.yml`,
  Elliot to confirm) and keeps the RTL preset lists for itself.
- 2026-11-15 — **Round 3: compare agent started** (Opus, high; brief
  `round3/prompt-compare.md` with an addendum from both reports).

- 2026-11-15 — **Round 3: measurement done** (Opus, high; Claude saved the
  report to scratchpad `round3/report-measure.md` for the compare agent).
  Model-only counters, outside `diagnostics_v4` (the DPI never compares
  them; RTL results omit them), in a new top-level `model_only_counters`
  object in result.json; spec in `docs/metrics.md` "Model-only counters".
  `data_miss_causes` (cold, cache_replacement, coherence,
  false_invalidation, directory_replacement, split_replacement, software;
  sums to `cache_data_misses`), `permission_miss_causes` (shared_grant,
  coherence, collateral_downgrade; sums to `cache_permission_misses`), and
  `bypass_eligible_lookups` (upper bound; region: owner M, or S in the mask
  for GetS; dual: no line entry and the requester's own region entry; line
  and software 0). The latest fill, downgrade or invalidation per agent per
  line decides a miss's cause. Core change limited to two lookup facts on
  each demand event; Metrics decides. New traces
  `miss-causes-{line,region,dual}-v1` plus hand derivations on existing
  traces in `workloads/tests/README.md`; replay groups `miss-cause-traces`
  (all hand values matched first time) and `miss-cause-sums` (property
  test, 2,812 runs). `scripts/run_model.py` now requires and validates the
  new object. Existing counters unchanged: 3,306/3,306 runs against the
  pre-round runner, 600/600 against the 20c7b8e baseline. `make
  model-test`, `make workload-test`, `make check`: rc 0. No trace or
  existing expected value changed; two format tests updated. Claude told
  the workloads agent to stop using the frozen runner for `run_model.py`
  runs, and fixed the scratchpad `model_baseline.sh` glob (it predated the
  config move). Decisions under Blocked.

- 2026-11-15 — **Docs audit started** (Elliot asked: agents use the docs as
  the reference for the repository's state). One Sonnet agent, report
  only, no builds: checks every current-state doc (README, AGENTS.md,
  IMPROVEMENTS.md, the specs, decision status lines, every README beside
  code, results/README.md, tasks.md Now/Next/Later/Blocked, the live
  direction plan) against the code, make files, configs and tests; files
  round 3 is editing are marked "in flux". Claude applies the fixes after
  round 3. Brief and report: session scratchpad `docaudit/`.

- 2026-11-15 — **Real access streams planned** (Elliot: a real-trace step
  will come, mechanism open). `IMPROVEMENTS.md` items 22 and 24 now
  recommend "Do, after round 3's workloads", 23 "Maybe, with 22" (Chosen
  left to Elliot); the direction plan's order gains step 3 for them; Next
  gains a line.

- 2026-11-15 — **Future work saved** (Elliot asked). `IMPROVEMENTS.md`: new
  section "After the novelty review" with items 33–46 (33–38 are round 3,
  chosen; 39–46 carry Claude's recommendation, undecided); items 11, 15 and
  16 now say "revisit" (as 41, 39, and if no split fixes dual's
  thrashing); Phase 3A reordered (round 3, then candidates from its
  counters, then the row-14 headline and sweeps, on hold), 3C includes 46.
  New plan `docs/plans/2026-11-15-novelty-direction.md` (live, linked from
  Now and Next) with the eight research reports copied to
  `docs/plans/2026-11-15-novelty-review/`. Next rewritten to point at them;
  the met 10/26 and 11/09 milestone entries moved to the end of Done.
  `make check`: 55 documents, 648 links, pass.

- 2026-11-15 — **Modern-workloads research reported** (Opus, high,
  read-only; vLLM, CXL 1.1 spec and MGD read locally; others labeled).
  Verdict: a re-evaluation of directory granularity on modern workloads is
  defensible and distinct as a scoped evaluation (every granularity study
  found used 2005-2016 workloads; Giri and Cohmeleon vary only the
  coherence mode; CXL-era papers are cacheline-only), but not as a claim
  that modern workloads change the answer. Three patterns untested by
  granularity studies: KV blocks that change owner (in-place offload,
  prefill/decode split, shared pools), a CPU tool phase sharing the
  directory with the accelerator's reused data (the multiprogrammed case
  MGD left for future work), and CXL 1.1's page-grain bias table against
  line snoop filters. Recommends generators `llm_serve_paged`,
  `agentic_colocate` and `moe_hybrid` (mainly for the software column),
  each needing a below-1x directory budget sweep or silent clean
  evictions. Report: scratchpad `novelty2/modern.md`; PDFs in
  `novelty-sources/`. All three second-round reports in; combined
  recommendation under Blocked.

- 2026-11-15 — **Filters and other-ideas research reported** (Opus, high,
  read-only; Flask HPCA 2015 and Rainbow read in full, others labeled read,
  snippet or recalled). Verdict: a probe or Bloom filter is not novel here
  (snoop and probe filters, JETTY, RegionScout, Tagless, Stash, Flask and
  Rainbow cover every family); the one combination not found in print is
  an exact owner-bypass table, dual's region owner used as an HSC-style
  region-buffer permission at the accelerator, which MGD §7 names as future
  work. On the current traces a filter would barely help (gain capped near
  1% except `read_shared` at half budget in dual mode), and at equal bits
  extra line entries beat a properly sized filter (Flask needs about 32
  bits per tracked block). Safety rule: a false positive is safe only where
  a positive adds work (a probe, a withheld exclusive grant); a filter that
  skips work (a bypass) must be exact. Ranked ideas: (1) owner bypass (cuts
  lookups by the owner-hit share; needs the bypass-eligible counter first),
  (2) sectored region entries (R×(A+1) bits; would remove region mode's
  false invalidations, 2,490 → 0 on `bulk_shared`), (3) a hidden-sharer
  counting filter. Dead-block replacement, Cuckoo tables and sharer-vector
  compression would not help. Report: scratchpad `novelty2/filters.md`;
  papers in `novelty2/papers/`. Waiting on the modern-workloads agent.

- 2026-11-15 — **Workload research reported** (Sonnet, read-only; sources
  read at search-snippet level, some recalled, predicted winners are
  inference, nothing simulated). Proposes 8 ranked workloads with generator
  sketches: `partitioned_reuse` (private shards that fit the cache, many
  passes, a few shared lines), `embed_zipf` (skewed embedding or RAG-index
  lookups with hot-row updates), `taskq_steal` (shared task queue with a
  fetch-add claim counter), `graph_hybrid` (BFS switching between CPU and
  accelerator by frontier size), `kv_offload` (paged KV cache in CPU memory
  with CPU appends), `net_ring` (descriptor rings with recycled packet
  buffers), `stream_join` (interleaved hash-table inserts and probes),
  `frame_pipeline` (a control case that favors software). Sizing rules:
  reused set at 0.6-0.8 of the cache, line table 0.25-1.0x total cached
  lines, regions of 4/16/64 lines, dual split 25/50/75. Proposes a
  `handoff_scope` option so software HANDOFFs cover whole structures, not
  exact lines. Open issue: the model rejects a handoff when the consumer
  holds a dirty line in the range, so whole-structure handoffs need
  layouts that avoid it. Report: scratchpad `novelty2/workloads.md`
  (~4,000 words). Waiting on the filters and modern-workloads agents.

- 2026-11-15 — **Second research round started** (Elliot asked). The row-14
  headline and its sweeps wait for better workloads and possible stretch
  goals. Three read-only agents with web search, in parallel: Sonnet,
  better CPU-accelerator workloads (what stresses the CPU, the
  accelerator, or both; which favor line, region, dual or software; sized
  so coherence matters, not cache capacity); Opus (high), probe and Bloom
  filters (novel here? would they help?) plus ideas from other areas of
  architecture; Opus (high), what prior work misses for modern workloads
  (LLM inference, agentic loops, RAG, embeddings, CXL). Measured diagnosis
  given to all three (scratchpad `novelty2/diagnosis.md`): in line mode
  most misses come from the agent's own 64-line cache evicting the line
  (`handoff`: 5,120 lookups, 4,992 lines evicted by cache replacement, 0
  coherence invalidations), and that share is identical in every mode.
  Briefs and reports: scratchpad `novelty2/`.

- 2026-11-15 — **Novelty review: synthesis reported** (Opus, read-only;
  checked 16 claims against the papers and `results/mode-compare/`).
  Mechanism novel? No: dual mode follows MGD's Dual-Grain Directory in
  every lookup case (MICRO 2013 §3.1-3.4), with only simplifications (two
  fixed tables, no merge); region mode is HSC's region directory without
  the region buffer that gives HSC its benefit (§4.1, §4.3). Project
  distinct and worth its claims? Distinct but narrow, not yet worth its
  current claims: no study found compares line, region and dual-grain
  directories plus software on CPU-accelerator patterns at equal tracking
  bits, but under the exclusive grant no mode beats line mode by more than
  3.2% on lookups, invalidations, writebacks or traffic bytes. Corrections
  to the reviewers: critic B's 1.7% holds only for lookups under the
  exclusive grant (under the shared grant dual beats line by 48.6%, from
  the E state); SAHC and TR-1798 overlap less than critic A said; a
  software column does exist in prior work (Giri et al., NOCS 2018), but
  none varies directory granularity; seed spread is 0 for 5 of 9
  workloads. Recommends: reframe as a re-evaluation (statement in the
  report); claim fixes in README, proposal, protocol and results/README;
  experiments ranked: misses by cause, row-14 headline with dual-split and
  region-size sweeps, an MGD-style storage sweep on a workload that reuses
  a private working set, a software column on a workload that needs
  hardware coherence, a bypass-eligible lookups counter; 8 citations. See
  Blocked. Report: scratchpad `novelty/synthesis.md`.

- 2026-11-15 — **Novelty review: synthesis started** (Opus, high effort,
  read-only). It checks the claims that carry the most weight itself (MGD's
  Dual-Grain Directory against 0005, HSC's region buffer, SAHC and
  TR-1798, critic B's numbers in `results/mode-compare/`), rules separately
  on whether the mechanism is new and whether the project's contribution
  holds up, and ranks what to do next. Brief: scratchpad
  `novelty/prompt-synthesis.md`.

- 2026-11-15 — **Novelty review: critic A (prior work) reported** (Opus,
  read-only; MGD read in full, many others at abstract level, labeled).
  Verdict: dual mode is, rule for rule, MGD's Dual-Grain Directory (§3)
  simplified to two fixed tables; region mode is HSC's region directory
  without the region buffer; the CPU-accelerator "hardware, region or
  software?" question is covered by HSC, SAHC and Cohesion; no mechanism is
  new. Survives: the equal-budget side-by-side comparison of line, region,
  dual (and software) on accelerator-style traces in one verified model and
  RTL, if framed as a re-evaluation rather than a proposal. Uncited work to
  add: SAHC (MEMSYS 2016), UW TR-1798 (2013), SCT (MICRO 2012), Cohesion
  (ISCA 2010), an AMD patent (US 11,119,926, separate region and line
  arrays) and a Microsoft snoop-filter patent (US 12,360,903), plus others.
  Framing problem: `proposal.md:4` and `README.md:11-13` pose dual
  granularity as open. Report: scratchpad `novelty/critic-prior-work.md`;
  papers in `novelty-sources/`. All three reports in; synthesis next.

- 2026-11-15 — **Novelty review: critic B (holes) reported** (Opus,
  read-only; read MGD and HSC in full, Cantin, Spandex and the CXL paper at
  abstract level, CHI and CXL.cache from memory, labeled). Verdict: the
  model and RTL are well verified, but the one experiment cannot show a
  granularity benefit; at equal storage no mode beats line mode by more
  than 1.7% on any workload. Holes that invalidate a conclusion: region
  mode has no region-permission bypass (`protocol.md` ~252-254), which is
  HSC's whole benefit, so it can only tie or lose on lookups; finding 4
  comes from dual's fixed half split and no merging (MGD §5.6). Holes that
  weaken: lookups equal misses in all 324 rows and 64-line caches make
  most misses capacity misses (`handoff` has 0 coherence invalidations);
  the runs use the pre-0007 settings; no concurrency or timing; no
  software column and no trace that needs hardware coherence; 3 seeds give
  zero spread on half the workloads. Claim fixes: README promises latency,
  flushes and four modes; `results/README.md` says no traffic bytes though
  `raw.csv` has them; others. Findings: 1 survives as a method check, 2 and
  3 expected by construction, 4 does not survive, 5's numbers stand but not
  its explanation. Cheapest fixes: row-14 headline with a dual-split sweep;
  misses by cause; an MGD-style storage sweep on traces that reuse a
  private working set; a region bypass or call region mode storage-only;
  the software column plus a workload where exact handoffs are impossible.
  Report: scratchpad `novelty/critic-holes.md`; papers in `novelty/papers/`.
  Waiting on critic A.

- 2026-11-15 — **Novelty review: defender reported** (Opus, read-only; read
  MGD, HSC and Wisconsin TR-1798 in full, others from abstracts or memory,
  labeled). Verdict: the mechanism is not new (dual mode is a simplified
  MGD dual-grain directory, as 0005 says); what is distinct is the
  comparison: line, region and dual directories side by side at equal
  tracking bits on CPU-accelerator traces, costs attributed by cause, RTL
  checked against the model. Adds an uncited close work (TR-1798, a second
  dual-grain CMP directory). Concedes: no software column in results, only
  the read-grant option in results, no HSC region buffer, 4-line regions
  (MGD and HSC use 1 KB), 3 seeds, small caches, thin CPU-accelerator
  setting (2 agents, equal caches). Top experiments: software column,
  sweep of dual's table split (or MGD's shared table), region-size sweep at
  the headline setup. Report: scratchpad `novelty/defender.md`; paper
  texts in `defender-papers/`. Waiting on the two critics.

- 2026-11-15 — **Novelty review started** (Elliot asked, after learning more
  about coherence, whether the project is unique enough). Three Opus
  (high effort) agents, read-only, with web search, in parallel: critic A
  (prior work overlap: MGD, HSC, CGCT, Spandex, the CXL paper, and uncited
  work such as RegionScout, region coherence arrays, adaptive-granularity
  and CPU-GPU coherence), critic B (holes in the evaluation, protocol and
  claims), and a defender (what is distinct). Then one synthesis agent
  decides which side wins. Briefs and reports: session scratchpad
  `novelty/`.

- 2026-11-15 — **Everything merged to main** (Elliot: commits 8b2ca5e and
  635baf9 on `elliot/dev`, then PR #2, merge 20468a3). Claude checked after
  `git fetch`: `origin/elliot/dev` is an ancestor of `origin/main` and the
  two trees are identical. Still only local (untracked): `AGENTS.md`,
  `IMPROVEMENTS.md`, `docs/proposal.md`, `docs/tasks.md`, `docs/plans/`,
  `docs/task-log/`, `results/README.md`, `results/mode-compare/summary.md`.

- 2026-11-15 — **Docs Joydeep needs staged** (Elliot asked, after his commit
  8b2ca5e). `git add` of 26 files (+9,994 / −171): the 0007 updates to the
  six tracked docs (`protocol.md`, `metrics.md`, `configuration.md`,
  `trace-format.md`, `tb/sim/README.md`, `workloads/generators/README.md`);
  decisions 0001, 0003–0007 and their README; `workloads/tests/README.md`,
  `docs/README.md`, `configs/README.md`; the READMEs in `model/`,
  `model/include/`, `model/tests/`, `tb/dpi/`, `tb/assertions/`, `scripts/`;
  `docs/style-guides/` (both guides, README, LICENSE). Left unstaged for
  Elliot: `AGENTS.md`, `docs/tasks.md`, `IMPROVEMENTS.md`,
  `docs/proposal.md`, `results/README.md`, `results/mode-compare/summary.md`,
  `docs/plans/`, `docs/task-log/`. Links from the committed and staged docs
  that still point at unstaged files: `docs/tasks.md` (3), `docs/proposal.md`
  (3), `AGENTS.md`, `IMPROVEMENTS.md`, `results/README.md` (1 each), and 7
  links to `docs/plans/` or `docs/task-log/`. Nothing committed.

- 2026-11-15 — **Staging updated** (Elliot asked, configs included). `git
  add -A -- . ':(exclude)*.md'`, then `git restore --staged
  docs/style-guides/LICENSE` (part of the uncommitted style-guide copy).
  Staged: 200 files (+11,714 / −1,834): source, tests, traces, presets, 60
  config files (the 57 moved ones at their new paths with the old paths
  removed, which git mostly shows as renames, plus `default.yml` and two
  experiment files), the `results/mode-compare/` data, and
  `tb/sim/pkg_check/*.yml`. No Markdown and nothing under `docs/` is
  staged; nothing committed.

- 2026-11-15 — **Mode comparison rerun after the config move** (Elliot
  asked; Claude). `make compare COMPARE_JOBS=4` (pinned): 324 of 324 runs,
  66.8 s. Against the previous results (saved in the session scratchpad
  `compare/results-before-cfgmove/`): `summary.csv` and `summary.md`
  identical; in `raw.csv` only `preset_sha256` (the presets' comments now
  name `configs/workloads/...`) and `result_path` differ; `run-details.json`
  differs only in hashes and link time. `results/mode-compare/experiment.yml`
  again matches `configs/experiments/mode-compare.yml`.

- 2026-11-15 — **Configs grouped by mode; README fixed** (Elliot chose "by
  mode, keep names"; Claude). The 57 flat configs moved to `configs/line/`
  (16), `region/` (19), `dual/` (18), `software/` (2) and `workloads/` (2);
  `default.yml` and `experiments/` stay. File names are unchanged, so RTL
  case names and build hashes (from file contents) are unchanged. Every
  `configs/<mode>-*.yml` reference was rewritten in 81 files (code, tests,
  traces' header comments, presets' comments, make files, docs; not
  `docs/plans/` or `docs/task-log/`, which keep the names of their time);
  `configs/README.md` links and intro updated; `model/tests/replay_test.cc`
  built paths as `configs/<name>.yml`, so it gained one `config_path()`
  (first failure: `region-traces: FAIL: config_file.is_open()`). Backup of
  the touched files before the move: session scratchpad
  `cfgmove/before.tgz`. README: removed "no cross-mode evaluation results
  yet" and "results/ (empty so far)"; added the six newer generators, the
  set-associative tables and traffic counters, the first mode comparison, a
  first-run section (clone, `make setup`, `make model-test`, smoke tier), a
  `make workload-test` row, the `mk/local.mk` override for the VCS paths,
  and the new `configs/` layout. Checks (pinned to CPUs 24-31, nice 10):
  `make model-test` exit 0 (89 Python tests OK, 2 skipped), `make
  workload-test` 0, `make sv-lint` 0, `make sv-format-check` 0, `make check`
  0 (46 documents; `prompt.md` was removed by Elliot); `make rtl-test`
  850/850 in 549 s (simvs rebuilt), RTL baseline 369 results 0
  differences, 850 logs 0 cycle differences against
  `regress-fix/rtl-after/`.

- 2026-11-15 — **Mode comparison rerun** (Elliot said yes; Claude). `make
  compare COMPARE_JOBS=4` (pinned to CPUs 24-31): 324 of 324 runs, 52 s.
  The previous `results/mode-compare/` is saved in the session scratchpad
  `compare/results-before/`. The new tracking-bits formula (0007 row 10)
  changes every budget (full 3968 bits, half 1984) and dual's split (64 / 66
  and 32 / 33, was 63 / 66 and 31 / 32), so the 108 runs whose L or E moved
  have new counters; the 216 runs with the same L and E have identical
  counters (checked column by column), so the model itself is unchanged.
  `raw.csv` gains the v4 counters and trace columns. `results/README.md`
  findings rechecked against the new `summary.md`: all five still hold;
  four numbers updated (budgets about 3,970 / 1,980 bits, dual's 64 line
  entries, `sparse_gather` half-budget evictions 268, `flag_queue` full-budget
  dual evictions 45, was 62). `make check` passes. Nothing staged.

- 2026-11-15 — **Regression safety fixes** (Opus agent; Claude rechecked).
  S1: a license failure pauses every launch (30 s, then 60 s), then one job
  at a time until a checkout succeeds; 3 failures in a row stop the run
  (remaining cases `NOT RUN`, non-zero exit); tested with the real Pool and
  fake jobs (dead server: 10 launches, then stop). S2: a job is recorded
  right after Popen. S3: lock fds passed to children, PR_SET_PDEATHSIG on
  direct children, builds under a `GROUP_TERM` wrapper; SIGKILL of the
  pool leaves 0 processes (7 before the wrapper); left: a child that
  ignores SIGTERM or uses `setsid` outlives it and keeps the lock. S4:
  `quick_check.py` and `compare_modes.py` pin and nice themselves through
  `rtl_test.pin_process()`; `compare_modes.py --jobs` takes 1..8; `make
  sim` and `make line-rtl-test` take both locks with `flock -n` and refuse
  while one is held. S5: second lock `build/.rtl-test.lock`. B1: a failed
  first model build fails the other model-linked builds without running
  them. B2: output dirs carry a `.rtl-test-output` marker, required before
  clearing; a `complete: true` summary is refused outside `runs/rtl-test`.
  B3: one-line error and exit 1 on any exception; odd /proc readings count
  as busy; a line to stderr after 60 s with no launch. Case-phase cap 2
  (Blocked). Job count capped at the caller's affinity; ignored SIGHUP
  kept (`nohup` works). `test_rtl_test.py`: 58 tests, run without VCS
  variables and with a temp `--out`. Checks: model-test, check, sv-lint,
  sv-format-check pass; smoke 6/6, core 84/84 (37.1 s warm); interrupt
  tests (INT, TERM, KILL; builds and cases) leave 0 processes; `make
  compare` tiny experiment at `COMPARE_JOBS=8` 84/84, `=9` refused; full
  run 850/850 in 368.2 s warm (phase 2 355.9 s). Rechecked by Claude:
  `complete: true`, RTL baseline 369 results 0 differences, 850 logs
  (588,598 record cycles) identical to `regress/rtl-after/`, 58 + 26 unit
  tests and `make check` pass, nothing staged, no process left. Monitor
  stopped; its peaks over the whole speedup work: 5.99 cores, 1.69 GB,
  MemAvailable >= 29.6 GB, no swap growth, load1 <= 7.3. Its 6 alerts were
  all about affinity, none about cores or memory: work started before the
  pool pinned itself (one measurement simv, three compile steps), wrapper
  shells, and one bug in its own rule (fixed).

- 2026-11-15 — **Governed parallel RTL regression** (Elliot approved the
  four ideas from a read-only research agent; Opus implementer; a Sonnet
  agent monitored our CPU, memory and affinity throughout). `rtl_test.py`
  pins itself and every child to 8 CPUs (24-31) with `sched_setaffinity`,
  verifies it, runs at nice +10, and holds a per-user lock so two
  regressions can't overlap; `-j auto|1..8` (9+ refused). A governor
  checks load (`min(N, max(1, CPUs - load1 - CPUs/4))`) and memory (start
  only above a 9.3 GiB reserve, nothing below 5.0 GiB) before each job;
  measured peaks: compile 0.28 GiB, 16-agent sim 0.12 GiB. Phase 1 builds
  each distinct simv in parallel (`SIM_DEBUG=0`, `build/vcs-nodebug/`;
  `make sim` keeps the debug flavor in `build/vcs/`), phase 2 runs simv
  directly in a per-case dir; process groups with SIGTERM then SIGKILL on
  interrupt; VCS license failures retried with back-off. A filtered or
  tiered run writes `runs/rtl-test-subset/` with `"complete": false` and
  never touches `runs/rtl-test/`. Tiers: full 850, core 84, smoke 6;
  `make quick` picks checks from the changed files. New case
  `dual-upgrade-touch-v1` on the dual tree_plru options twin (850). AGENTS.md
  rule changed to one regression or `make sim` per checkout, parallel only
  through the pool, never above 8 cores. Timings: full 486 s cold / 438 s
  (serial was ~651 s); core 37-43 s (-j 8), 64 s (-j 1); smoke 9 s; the
  case phase stops scaling beyond 2 jobs (likely VCS license checkout).
  Measured peaks (implementer's sampler): 8.00 cores over 0.5 s, 6.98 over
  10 s, 1.80 GiB, 0 processes outside CPUs 24-31; monitor: 5.99 cores,
  1.69 GB, MemAvailable >= 29.6 GB, no swap growth (its early affinity
  alerts were from unpinned parent shells; rule narrowed). Rechecked by
  Claude: 850/850 `complete: true`, RTL baseline 369/369, 849 earlier logs
  identical to `final/rtl-after/`, nothing staged, no process left.
  Independent safety review (Opus, read-only plus smoke/core runs and
  probes on a scratch copy): no break of Elliot's rules in normal use; the
  stale-simv logic follows vcs.mk exactly (checked by touching .sv, .hpp
  and .cc files in a copy); shutdown, flavor separation and subset refusals
  hold. Found: no pool-wide license back-off or circuit breaker (S1); a
  child recorded only after its log closes (S2); SIGKILL of the pool frees
  the lock while children run (S3); `quick_check.py`, `make sim` and
  `compare_modes.py --jobs` not pinned or locked (S4); the lock is per
  machine on an NFS checkout (S5); a failed first model build lets the
  rest race on `build/model/` (B1); the output-clearing check accepts any
  dir with `run.log` (B2); unexpected errors end without a message (B3);
  test gaps (a unit test runs the real script against `runs/rtl-test`).
  Recommends a separate case-phase cap of 2 jobs (no speed gain above 2,
  ~3.5x fewer simvs on the shared license server). All sent to an Opus fix
  agent, with the case cap defaulting to 2 for Elliot to confirm.
- 2026-11-15 — **Delta review of the final-review fixes** (Opus subagent,
  read-only plus 16 mutation runs on copies; advisor asked for it because
  both fix agents edited after the final review). No bug; every RTL hunk
  is inside a checker block; the `OneTable_A` rewrite is equivalent given
  `RegionInSet_A`; `GrantAfterProbes_A`'s replacement term is right and a
  mutant that only it kills was found (grant mid region-victim); the new
  touch assertions are live at one set; `dual-upgrade-touch-v1` recounted
  from the spec (62 messages, all 28 v3 counters) matches README, replay
  test and `rtl_test.py`; the docs edits are right except below. Claude
  fixed: protocol.md "default values" (configuration has no defaults: now
  allowed values plus `configs/default.yml` as an example), the probe row
  in the message table, the repeated Upgrade promotion sentence (now a
  link), metrics.md's proposed table-probe rules separated from the live
  rules, and two README wordings; `make check` OK. One missing case
  (`dual-upgrade-touch-v1` on the dual tree_plru options twin) goes to the
  regression-speedup agent, to add after its equivalence run.
- 2026-11-15 — **Final suite run by Claude** (after every fix, one
  simulation at a time): `make model-test`, `make workload-test`,
  `make check` (47 documents, 622 links), `make sv-lint`,
  `make sv-format-check` all exit 0; `make rtl-test` 849/849 (09:01–09:12,
  saved to scratchpad `final/rtl-after/`). RTL baseline (20c7b8e) 369/369
  equal; record cycles identical to `finalfix/rtl-after/` (849 logs,
  588,590 lines) and, for the 558 cases before Phase 3B, to
  `p2bfix/rtl-after/` (416,383 lines). Model baseline: all 600 20c7b8e runs
  have equal counters and configuration; the only other differences are new
  `.status`/`.err` files for runs the base did not have and that fail by
  design (`three-sharers-v1` on 2-agent configs, hardware traces without
  HANDOFFs on the software configs, the software reject trace). No source
  file changed during the run.
- 2026-11-15 — **Final review fixes, RTL side** (Opus subagent; checker
  blocks, SVA, tests and docs only). (1) `GrantAfterProbes_A` now also
  requires no unsent probe and no replacement in progress; both early-grant
  mutants die. (2) Wide-agent cases: `random-tiny` at 16 agents on
  set-associative forward/permission twins in all three modes and one at 5
  agents (dual); `high_agents_uncounted` dies. (3) `TouchHoldsLine_A`,
  `TouchHoldsUnit_A`, `RegionTouchHoldsUnit_A` and a cache
  `PointerAdvances_A` check the touched way holds the unit; `fwd_touch_way0`
  now dies in SVA. (4) New hand-counted trace `dual-upgrade-touch-v1` with
  config `configs/dual/dual-sets-plru-perm.yml` (model matched the hand count
  first time; `upgrade_no_region_touch` dies at seq 5). (5) README notes on
  set-membership checks and the `empty_probe` limit. (6) `$sampled` in
  assertion messages; `OneTable_A` searches only the line's region set
  (dual compile 125.7 s → 14.9 s, simulation 100.4 s → 8.3 s on a
  512/128-entry config); 0003 watchdog formula, plan status and counts;
  `rtl_test.py` deletes a case's old `sim.log` and `result.json` before
  running. 849 cases (291 new in 3B). Agent: `make rtl-test` 849/849 in
  18.5 min, 842 earlier logs identical to `p3bfix/rtl-after/`, RTL baseline
  369/369. Claude added `dual-sets-plru-perm.yml` to `configs/README.md`
  and removed a stale "no other config" clause from
  `configs/line/line-sets-plru-perm.yml`'s header.
- 2026-11-15 — **Final review, part B: RTL, testbench, DPI, regression**
  (Fable subagent, high effort, read-only plus mutations on copies). No RTL
  bug and no RTL/model mismatch; 58 unmutated control runs at A = 3, 5 and
  16, unequal caches, 4-way tree_plru, 3 sets, direct-mapped, headline ways,
  all passed; the case list reproduces 842 and 0003's table. Gaps:
  (1, medium, predates 0007) `GrantAfterProbes_A` ignores probes not yet
  sent, so a grant before the last ProbeI passes SVA and DPI; (2) the
  16-agent cases never hit or evict on a high agent ID, and no case has
  5–8 agents; (3) touch and pointer assertions take the way from the RTL's
  own signal; (4) no directed kill for a dual Upgrade's region touch;
  (5) set-membership checks are self-consistent (document it). Quality:
  unsampled values in five assertion messages, `OneTable_A`'s E × L
  generate loop makes dual compile and simulation ~10× slower, stale 0003
  watchdog formula and plan counts, `rtl_test.py` can copy a previous
  case's files after a failed build. All sent to an Opus fix agent; part
  A's doc items to a Sonnet docs agent at the same time (disjoint files).
  Docs agent done: 0007 status line, region promotion on Upgrade
  (protocol.md), the target-line rule in one place, configs/README counts
  and experiments text, three metrics counters marked proposed,
  IMPROVEMENTS.md statuses and counts, model/README test list, one date
  removed; `make check` OK. Claude rewrapped the 0007 status line.
  Claude updated docs/tasks.md's own stale lines (spec status, the "Later"
  forwarding and permission items, the RTL reject list) and recorded the
  Phase 3A preparation items under Blocked.
- 2026-11-15 — **Final review, part A: specs, model, scripts, workloads**
  (Opus subagent, read-only). No model bug; every 0007 row is in the specs
  and the model (row 14 is Phase 3A). Six hand-derived cross-feature traces
  (silent + forward in region mode, a 4-agent dual split with forward and
  Upgrade, software at 16 agents with tree_plru, dual region victims under
  tree_plru, silent + exclusive + forward with a 2-way table, region Upgrade
  to a silently evicted sharer) matched in every counter; a sweep of 2940
  runs (A = 7 and 16, odd set counts, all 16 option settings, software)
  had 0 failures. Six README hand counts recounted and matched. Model
  baseline: all 600 pairs equal. `make model-test` and `make workload-test`
  pass. Headline-size replay of 1.1M records at `--full-check-every 1000`:
  2.1–5.1 s per mode. Findings were stale or duplicated doc text, plus two
  Phase 3A preparations: `compare_modes.py` still fixes 2 agents and equal
  cache sizes, and `configs/workloads/workloads-headline.yml` uses `memory`/`data`
  where row 14 says `forward`/`permission`. Fixes after part B reports.
- 2026-11-15 — **Phase 3B review fixes** (Opus subagent). (1) New
  `DemandEntryStable_A` and `RegionDemandEntryStable_A` in the directory's
  checker block: a demand's table entries stay unchanged from acceptance to
  Commit except allocation at acceptance, a victim slot's reuse, and the
  publication at Commit (each tied to a protocol rule); they replace
  `RegionPublishNotEarly_A`. All 8 of the reviewer's early-publication
  mutations and 5 more now fail. (2) New hand-counted trace
  `upgrade-touch-v1` (nonzero data, three lines in one 2-way set; under
  tree_plru the Upgrade's touch makes seq 5 evict clean B, under
  round_robin dirty A) and config `configs/line/line-sets-plru-perm.yml`; model
  matched the hand count first time; 13 touch and dropped-byte mutations
  fail at seq 4. (3) Forward and permission cases at 3 and 16 agents with
  FwdData between high agent IDs (6 cases, generated twins and trace).
  (4) Twins with exclusive + forward + data and shared + forward +
  permission (18 cases), `region-fwd-above-v1` in the option replays (3).
  Case count 842 (284 new in 3B), updated in 0003, the plan and
  `tb/sim/README.md`. Commands (agent): `make model-test`, `make sv-lint`,
  `make sv-format-check`, `make check` (exit 0); `make rtl-test` 842/842.
  Rechecked by Claude: RTL baseline 369/369, 800 earlier logs (567,656
  record-cycle lines) identical to `p3b2/rtl-after/`, no simulator running,
  nothing staged. Claude fixed the intro of `workloads/tests/README.md`
  (Upgrade also runs in the RTL); `make check` OK.
- 2026-11-15 — **Phase 3B independent review** (Opus subagent, read-only
  plus mutations on copies). No RTL bug and no spec mismatch; RTL, model and
  protocol agree for forwarding and Upgrade; hand recounts of forward-v1,
  region-fwd-above-v1 and upgrade-v1 (three modes) match the README, replay
  tests and `rtl_test.py`; the options-twin change in 3B.2 judged sound
  (only Upgrade-related counters moved). Test gaps: (1, medium, predates 3B)
  a directory entry published before the demand's probes finish is caught
  by no check, since `PublishNotEarly_A` starts at the final cycle; (2) no
  directed case catches a dropped S copy or a missing Upgrade touch; (3) no
  option case at a non-power-of-two or 16 agents (the reviewer's own runs at
  A = 3 and 16 passed); (4) exclusive + forward + data and shared + forward
  + permission no longer run, and `region-fwd-above-v1` is missing from the
  option replays. Reviewer's commands: baseline 369/369, pre-3B cycles 0
  differ, `sv-lint`, `sv-format-check`, `check_docs.py` OK. All four sent to
  an Opus fix agent.
- 2026-11-15 — **Phase 3B.2 done: RTL Upgrade without data** (Opus
  subagent). `dgc_pkg` gains `UPGRADE`, `UPGRADE_PERMISSION` and
  `grant_t.has_data` (582 bits at A = 2). The cache sends Upgrade for a write
  that finds S under `permission` (one flop, `upgrade_q`, set at `op_req`
  acceptance) and keeps its bytes on a GrantM without data; the directory
  treats Upgrade as a demand (lookup, touch, `decide`'s GetM row, no split,
  no MemRead). Counters count Upgrade and `permission_only_grants`; the DPI
  subtracts permission-only grants from GrantM payload bytes.
  `validate_rtl_subset` accepts `permission`; `silent` and software stay
  rejected. New SVA `UpgradeFromSharer_A`, `PermissionGrant_A`,
  `GrantData_A`; `final_now` includes Upgrade, so `PublishNotEarly_A` covers
  it (a mutation confirms). 31 mutations on copies, each caught. The options
  twins now also set `permission`, so 65 twin cases added in 3B.1 have new
  cycles and counters (0003 gives them a new baseline); an intermediate run
  with the RTL change but the old twins matched 3B.1 exactly (767/767, 0
  cycle or JSON differences). 33 new cases. `upgrade-v1` alone misses a
  dropped Upgrade touch and dropped S bytes; other regression cases catch
  both (recorded in 0003 "As built: 3B.2"). Stale plan counts, config
  comments and READMEs fixed. Commands (agent): `make model-test`,
  `make sv-lint`, `make sv-format-check`, `make check` (exit 0);
  `make rtl-test` 800/800. Rechecked by Claude: RTL baseline 369/369 equal;
  the 558 pre-3B logs (416,383 record-cycle lines) identical to
  `p2bfix/rtl-after/`; against `p3b1/rtl-after/` only the 65 options-twin
  logs differ; no simulator running; nothing staged.
- 2026-11-15 — **Phase 3B.1 done: RTL direct forwarding** (Fable subagent,
  high effort). `dgc_pkg` gains `fwd_t` (579 bits), `probe_t.forward`
  (address now the target line), `presp_t.forwarded`, and all 19 `msg_e`
  values; the cache has a new holder state `StPrbFwd` and installs FwdData
  through the grant's install path (S for a read, M dirty for a write, same
  replacement touch); the directory skips the MemRead after a forwarded
  ProbeDone; `dgc_line_top` routes FwdData by comparing the requester field
  with each agent ID. `validate_rtl_subset` accepts `forward`. New SVA
  (`ProbeForward_A`, `ForwardedBit_A`, `NoReadAfterForward_A`,
  `FwdThenData_A`, `OneForward_A`, `ForwardToOther_A`, `FwdIntoInvalid_A`
  and others); 32 mutations on copies, each caught by a named assertion or
  the DPI except one weaker variant of the early-publish mutant (caught when
  the full `PublishNotEarly_A` antecedent is kept). New hand-counted trace
  `region-fwd-above-v1` (dirty line above a forwarded target, region mode).
  209 new RTL cases (`options/…`, on read-exclusive/forward twins and the
  forward configs, including tree_plru and 4-agent twins). Deviations from
  0003 section 6 recorded there under "As built: 3B.1". Commands (agent):
  `make model-test`, `make sv-lint`, `make sv-format-check`, `make check`
  (exit 0); `make rtl-test` 767/767. Rechecked by Claude: RTL baseline
  369/369 equal (`compare_results.py`), 558 earlier logs with 416,383
  record-cycle lines identical to `p2bfix/rtl-after/` (`compare_cycles.py`),
  no simulator left running, nothing staged. Stale text outside the agent's
  files (plan counts and section 6 anchor, forward-config "model only"
  comments, `configs/README.md`, `model/tests/README.md` cfg_sv groups,
  top-level README) passed to 3B.2.
- 2026-11-15 — **Phase 2B complete** (review fixes by a Sonnet subagent):
  the directory, region and cache replacement assertions now take the
  expected set from the transaction, plus converse assertions
  (`PointerAdvances_A`, `TreeUpdatesOnTouch_A`, and region versions) that
  the expected set does get the update. The reviewer's mutation (a dropped
  touch set) now fires `TreeUpdatesOnTouch_A` before the DPI, and mutations
  on copies fire every changed assertion, except one mutation that changes
  nothing in region mode. New `configs/{line,region,dual}-deep-a4.yml` (8-way
  caches, 16-way line table, 8-way region table, `tree_plru`) with
  `random-tiny` in the regression; `pkg_check` compares `msg_e` with the
  model's opcode names (skipping Upgrade and FwdData until 3B). Commands
  (fix agent): `make model-test`, `make sv-lint`, `make sv-format-check`,
  `make check` (exit 0), `make rtl-test` (558/558), RTL baseline 369/369,
  cycles of the 555 earlier cases identical. Phase 3B.1 (forwarding) next,
  given to a Fable subagent (high effort) as the hardest step.

- 2026-11-15 — **0003 amendment review** (fresh Opus subagent; docs only):
  sound; message order matches the model in every forwarding and Upgrade
  case checked, the deadlock argument holds against the cache FSM, widths
  (grant 582, probe 70, presp 583, fwd 579, req 581 at A = 2) and the 233-case
  arithmetic check out. Fixed in the docs: "proposal final" now requires a
  valid transaction (an idle `tx_q` looks like a GetS); `FwdThenData_A`
  allows ProbeData for other dirty lines; `UpgradeFromSharer_A` wording for
  region mode; `RegionProbeOrder_A` listed among probe-address users; the
  plan's file list and "supersedes" list. Left for 3B: `PublishNotEarly_A`
  checks nothing for a forwarded demand (recommendation, followed: OR the
  combinational "final now" term into its antecedent); case counts move to
  558 existing (2B fixes) → 761 → 791. Ran `scripts/check_docs.py` (47
  docs, 606 links).

- 2026-11-15 — **Phase 2B independent review** (fresh Opus subagent): no
  RTL/model mismatch. Verified by reading: slot layout, set index, width
  guards at one set and W = 1, `plru_victim`/`plru_touch` against the model's
  heap order, touch points, message causes message by message. Ran
  `make rtl-test` (555/555), counters vs the 20c7b8e baseline (369/369
  equal), cycles vs all three earlier baselines (0 lines differ), and 8
  manual runs with 3 sets everywhere and with 8-way/16-way trees (all pass).
  Findings: the directory and region replacement assertions and the cache's
  `TreeOnTouch_A` compare against the signal that picks the set, so a touch
  in the wrong set passes them (shown by mutation; only the DPI caught it);
  the regression never runs `tree_plru` at 8 or 16 ways, or a one-set tree;
  `msg_e` mirrors the model's opcode order with no check. All three given to
  a Sonnet subagent. For 3B: an `is_demand` helper for Upgrade, run Upgrade
  traces on a `tree_plru` set config too, the DPI's GrantM byte rule, FwdData
  counted from cache channels, touches on the FwdData and no-data grant
  installs. A 3-set RTL regression case stays manual (row 4).

- 2026-11-15 — **0003 amendment for Phase 3B written** (Opus subagent; docs
  only, no builds): new section 6 "Forwarding and Upgrade" (proposed) in
  0003, answering the plan's 12 questions: a per-cache FwdData output routed
  by `dgc_line_top` to the requester (`fwd_t`, no opcode), requester always
  ready in `StDemGrant` (asserted), probe `base` renamed `addr` (target line)
  plus a `forward` bit, `presp_t.forwarded`, `grant_t.has_data`, Upgrade
  `3'd4`, FwdData before ProbeData, Commit only in `StCommit` after every
  ProbeDone and MemAck, a new "proposal final" point, new assertions
  (`FwdNeverStalls_A`, `OneForward_A`, `CommitAfterProbes_A`, …), `msg_e` grows
  to 19, `validate_rtl_subset` accepts `forward` (3B.1) then `permission`
  (3B.2). Test plan: 233 new cases (555 → 758 → 788), options configs
  generated as twins in `rtl_test.py`. 0003's counter text updated for 2B
  stage 3. Ran `make check` (47 docs, 603 links). Six "Decisions for Elliot"
  in the amendment, recommendations followed. Independent review running.

- 2026-11-14 — **Phase 2B stage 3 done** (Opus subagent): the RTL counts
  `diagnostics_v4` (messages per opcode × cause in `dgc_line_counters` from
  every directory-side channel; `empty_probe` pulsed by the cache; cause from
  the active transaction, `cause_e` renumbered to the model's order and
  checked in `pkg_check`), the DPI compares every v4 counter after each
  record (bytes and link totals derived in the DPI and compared with the
  model's), RTL results are `diagnostics_v4` with five causes (software 0),
  `rtl_test.py` hand tuples compared by counter name (values unchanged) plus
  README traffic on the four traffic traces. Mutation checks: a release with
  coherence cause and a stuck `empty_probe` each fail (restored). Regression
  541 → 555: three-sharers on `*-sets-a4` (9), `cache-sizes-v1` (3), and
  region-table evictions on new `configs/{region,dual}-sets-a4-evict.yml` (2).
  Commands: `make model-test` (exit 0; dpi 39951 checks), `make sv-lint`,
  `make sv-format-check`, `make check` (exit 0), `make rtl-test` (555/555,
  14 min), RTL baseline 369/369 and stage 2's 534/534 counters equal, cycles
  of 541 logs identical, model output byte-identical before and after (4779
  runs), model baseline 600/600. Coverage limit: `empty_probe_targets` is 0
  in every RTL-subset run (silent is model only), so only the mutation tests
  it. 0003's counter text still to update (with the 3B amendment).

- 2026-11-14 — **Phase 2B stage 2 done** (Opus subagent): set-indexed
  caches and directory tables (line, region, dual's two) in RTL, index =
  unit number mod sets with a constant divisor, per-set `round_robin`
  pointers and `tree_plru` trees (`plru_victim`/`plru_touch` in `dgc_pkg`, the
  model's heap order), touch points copied from the model (including dual's
  touch of a region entry a line entry overrides). No FSM change; lookup and
  victim choice stay combinational, so cycles are unchanged. New in-module
  assertions (`SlotInSet_A`, `EntryInSet_A`, `RegionInSet_A`,
  `PointerOnAllocation_A`, `TreeOnTouch_A`), per-set DPI calls
  (`dgc_{cache,dir,region}_replacement(…, set, word, bits)`, RTL plan decision
  6), 0003 amended. Mutation checks: removing a cache hit touch, skipping the
  dual region touch, or moving a pointer on a hit each fails (files restored).
  Regression 468 → 541 (as planned): conflict traces × both policies, presets
  on the six `*-sets-{rr,plru}` configs, 4-agent presets on `*-sets-a4` (CPU
  caches 2 sets, accelerator 4: the first RTL test of role sizes),
  `pkg_check` on new `tb/sim/pkg_check/sets.yml`. Manual: three-set configs
  (decision 7) 5/5, a 64-way tree, 2..16 agents 15/15. Commands:
  `make model-test` (exit 0; cfg_sv 91, dpi 19,613 checks), `make sv-lint`,
  `make sv-format-check`, `make check` (exit 0), `make rtl-test` (541/541
  twice), RTL baseline 369/369, cycles of the 468 stage-1 cases identical,
  model baseline 600/600 equal. Coverage gap: the 4-way region table is never
  evicted in the regression.

- 2026-11-14 — **Phase 2B stage 1 done** (Opus subagent): `AGENTS` and
  `AGENT_W` from the generated package (every count 2–16 builds and runs
  producer-consumer: 15/15), per-instance cache size `NumSlots` from
  `cache_lines_of(agent)`, a `ProbeOrder_A` assertion (probes in increasing
  agent ID within a probe group; shown to fire with the directory's
  `lowest()` temporarily inverted, then restored), per-agent testbench and
  `dpi_check` slot counts, `pkg_check` at 16 agents. No FSM change; the
  directory is untouched. 0003 amended (AGENTS/AGENT_W row, `cache_lines_of`,
  watchdog K). Regression 374 → 468 cases (as the plan expected): the 46
  directed pairs on 4-agent twin configs (hand tuples checked), three-sharers
  on `{line,region,dual}-a4` × 3 seeds, 4-agent presets, `random` on small
  4-agent configs, 3- and 16-agent runs. New configs `*-a4.yml` (6) and
  `tb/sim/pkg_check/agents16.yml`; `cfg_sv_test` and `dgc_dpi_test` now read
  `configs/*-a4.yml`, so those configs must be committed with the tests.
  Commands: `make model-test` (exit 0; cfg_sv 97, dpi 6983 checks),
  `make sv-lint`, `make sv-format-check`, `make check` (exit 0),
  `make rtl-test` (468/468), RTL baseline 369/369 equal, per-record cycles of
  the 374 old cases identical (199,335 lines), 48 four-agent twins equal to
  their 2-agent counters. Deviation: differing CPU/accelerator sizes need
  sets (one `cache_ways` covers both roles), so stage 1's 4-agent configs use
  equal sizes; Claude's choice: leave them, since stage 2's `*-sets-a4`
  configs (CPU 8, accelerator 16 lines) test differing sizes.

- 2026-11-14 — **Phase 2A complete** (review fixes by a Sonnet subagent):
  the demand-probe target-line rule in protocol.md (one place; metrics
  links to it), the stale metrics clause removed, one wording for the
  options in configuration.md, three new hand-counted traces
  (`region-getm-fwd-v1`, `silent-then-write-v1` in three modes,
  `dual-upgrade-stale-v1`; the fixer re-derived every count from the spec
  and agreed with the reviewer) with configs `{line,region,dual}-silent-perm`,
  and two code-quality edits (no behavior change). Claude's checks on the
  final tree: `make model-test` (exit 0; core 549, replay 24768 checks),
  `make workload-test`, `make check`, `make sv-lint`, `make sv-format-check`
  (exit 0), `make rtl-test` (374/374), RTL baseline 369/369 equal, model
  baseline 600/600 equal. Phase 2B stage 1 (generated `AGENTS`) next.

- 2026-11-14 — **Phase 2A independent review** (fresh Opus subagent,
  read-only): no protocol bug. Recounted from protocol.md, without the
  README: `forward-v1`, `forward-scope-v1`, `upgrade-v1`, `silent-v1` (all
  modes) and `software-handoff-v1`, all matching. Checked that only the
  exactness invariants are skipped under `silent`, that a stale presence bit
  cannot hide another agent's copy, that an impossible Upgrade cannot occur
  on a legal trace, and software rule 1 before mutation. Stress with the full
  check every record: 13,140 option runs (180 hardware configs × 5 option
  sets), 7,200 contended random runs, and 720 software runs, 0 failures; 576
  forward/permission toggles differ in memory reads by exactly
  `forwarded_lines` or `permission_only_grants`. Findings, given to a Sonnet
  subagent to fix: a region probe carries no target line, which forwarding
  needs (spec gap; recommendation: the demand probe's address is the target
  line, base by alignment, no new bits); a stale clause in the metrics
  status; a wording mismatch in configuration.md; three hand-counted tests
  to add (forwarded GetM in region mode with another dirty line; a write to a
  silently evicted S line sends GetM, not Upgrade; a dual Upgrade with a stale
  sharer); two small code-quality items. For 3B: a forwarded region GetM
  never needs sibling promotion (the requester holds no line of the unit),
  and the DPI derives FwdData's dirty flag from the demand opcode.

- 2026-11-14 — **Phase 2A step 2 done** (Opus subagent): `dirty_transfer:
  forward`, `upgrade_grant: permission`, and `clean_eviction: silent` in the
  model, all hardware modes; model rejects lifted (`validate_model_config`
  then equalled `validate_config` and was removed); `cfg_sv` and the DPI
  still reject all three. New: 4 hand-counted traces (`forward-v1`,
  `forward-scope-v1`, `upgrade-v1`, `silent-v1`; 12 cases in the
  `option-traces` group, all matched first run; walkthrough in
  `workloads/tests/README.md` "Protocol options"), 9 configs
  `configs/{line,region,dual}-{forward,permission,silent}.yml`; the CACTI
  script reports software mode as having no tables. Sweep: 10 tiny presets
  and 43 directed traces on 29 configs, each option alone and all three
  together, full check every record: 6044 option runs, 0 failures; forward
  saves exactly `forwarded_lines` MemReads, permission saves exactly
  `permission_only_grants`. Finding: `silent` raised table evictions sharply
  on these tiny configs (gemm-tiny on line-pressure: 8 → 151 line-table
  evictions, 139 of whose probes found nothing), because entries `notify`
  would free stay valid. Test changes: traffic identities take the config,
  reject tests retargeted to invalid values, `metrics_mapping` extended
  (old values unchanged). Commands: `make model-test` (exit 0; replay 22063
  checks), `make workload-test` (89 OK, 2 skipped), `make check` (47 docs,
  566 links), `make sv-lint`, `make sv-format-check` (exit 0),
  `make rtl-test` (374/374), RTL baseline 369/369 equal, model baseline
  600/600 equal. Independent review next.

- 2026-11-14 — **Phase 2A step 1 done** (Opus subagent): spec text for rows
  6, 7, 8, 15 (protocol: Direct forwarding, Upgrades without data, Silent
  clean evictions, message table, demand rows, safety checks split by
  `notify`, Software baseline accepted; configuration and metrics to
  match). Software mode in the model: valid/dirty caches with the same
  sets and replacement, HANDOFF rules 1–4 (rule 1 is an InputError before
  any change), `Cause::Software`, a fifth `software` cause in model results
  (RTL results keep four), `tracking_bits` 0, the software cost C in the
  latency script. New: `configs/software-{default,evict}.yml`, 4
  hand-counted traces (`software-handoff`, `-handoff-reject`,
  `-missing-handoff` (labeled negative), `-evict`; all matched first run).
  Every tiny/small preset replays in software mode at 2–5 agents under both
  policies (176/176) and all 8 headline presets pass: no generator change
  was needed, and even `random` is valid in software mode (row 15 expected
  it not to be; it still gets no software column, as a stress test).
  Test changes: result-format ones (fifth cause), the software reject tests
  removed or retargeted to `dirty_transfer`. Commands: `make model-test`
  (exit 0; core 552, replay 14887 checks; first run failed in
  `dgc_dpi_test` and a generator hand dict on the fifth cause, fixed),
  `make workload-test` (89 OK, 2 skipped), `make check` (47 docs, 536
  links), `make sv-lint`, `make sv-format-check`, `make rtl-test`
  (374/374), RTL baseline 369/369 equal, model baseline 600/600 equal
  (compare script now accepts the added `software: 0`; Claude reran both).

- 2026-11-14 — **Phase 1 complete** (review fixes by a Sonnet subagent):
  model config rejects now carry the config path and name their field
  (`validate_model_config`); one shared `validate_rtl_subset` in `config.cc`
  used by `cfg_sv` and `dgc_open` (so the DPI now also rejects more than 2
  agents; `dgc_dpi_test` expectations for the old messages updated, plus an
  `agent_count: 4` case); the one-set budget rule in metrics.md; dead CACTI
  probe-counter code removed (16 nm is not usable: CACTI's 16–22 nm branch is
  commented out); statuses current in 0007, IMPROVEMENTS.md, metrics; the RTL
  subset stated only in configuration.md; process wording removed from
  source comments; headline runs documented with
  `WORKLOAD_FULL_CHECK_EVERY=1000`. Claude's checks after the fixes:
  `make model-test` (exit 0), `make rtl-test` (374/374), RTL baseline
  369/369 equal, model baseline 600/600 equal, `make check` (47 docs, 509
  links); the fix agent ran `make workload-test`, `make sv-lint`,
  `make sv-format-check` (exit 0). Open: metrics.md still lists the
  proposed `directory_line_probes`/`directory_region_probes`, which nothing
  emits. Phase 2A step 1 (Phase 2 spec text, software mode) next.

- 2026-11-14 — **Phase 1 independent review** (fresh Opus subagent,
  read-only): no correctness bug in the protocol core. It recounted from
  protocol.md `three-sharers-v1` (line), `line-sets-conflict-v1` under both
  policies, `cache-sizes-v1`, and the `producer-consumer-v1` traffic: all
  match the README and tests. It checked tree-PLRU by hand on 4- and 8-way
  examples run through the code, confirmed every changed test line is an
  allowed kind, and reran the baseline (600/600 equal), the 8 headline
  presets × 3 modes (24/24 at every-1000 checks), and 100 tiny-preset
  replays on the new configs (100/100). Findings: config rejects reported
  against the trace path and software's reject not naming `mode` (B1);
  `dgc_open` accepted more than 2 agents (B2); the one-set budget rule only
  in a docstring; dead CACTI probe-counter code; stale statuses in 0007,
  IMPROVEMENTS.md, and metrics; the RTL subset restated in five places;
  process wording in source comments; duplicate statistics computation; the
  default every-record check is impractically slow at headline size. All
  given to a Sonnet subagent to fix. Left for Elliot: the dual touch rule
  and CACTI choices (already under Blocked), and the items below.

- 2026-11-14 — **Phase 1 integrated** (Sonnet subagent for the fixes;
  Claude ran the checks). Fixes: metrics status and RTL-v3 sentence, DPI
  comments, recursive `flatten_counters` (dotted traffic columns in
  `raw.csv`; `summary.csv` unchanged), `estimate-test` inside `model-test`,
  manifest `agents` check in `run_model.py`, CACTI dual fallback (demand +
  release lookups, an upper bound for the region table, stated in the
  output), `configs/README.md` line. Real runs: `handoff-headline` (1.1M
  records, v4) gave a modeled 37.7 cycles per operation and a CACTI line
  table of 0.10 mm², 36 mW leakage. Claude's checks on the final tree:
  `make model-test` (exit 0; parser 240, core 540, replay 13552, poison 2033,
  cfg_sv 92, dpi 6364 checks; Python suites OK), `make workload-test` (OK,
  2 skipped), `make check` (47 docs, 507 links), `make sv-lint`,
  `make sv-format-check` (exit 0), `make rtl-test` (374/374, 6 min), RTL
  baseline 369/369 equal, model baseline 600/600 equal on v3 (no failed
  runs other than `three-sharers-v1` on 2-agent configs). Independent
  review next.

- 2026-11-14 — **Phase 1 part 3 done** (Opus subagent): the model writes
  `diagnostics_v4`: the v3 counters, then `forwarded_lines`,
  `permission_only_grants`, `silent_evictions`, `empty_probe_targets`, then
  `traffic_by_opcode` (19 opcodes × 5 causes × messages/control/payload/
  logical bytes) and `traffic_by_link` (5 classes). Messages come from
  existing events; one new event flag marks a probe that matched nothing.
  The v4 additions live in a separate `V4Counters`, so the DPI compare and
  RTL results stay `diagnostics_v3`. Hand-counted traffic for 4 traces
  (`workloads/tests/README.md` "Traffic"; matched first run). Test changes:
  JSON golden text now prefix + suffix, `Metrics(config)` construction, v4
  scope assertions, runner counters gain hand-counted v4 entries. Commands:
  `make model-test` (exit 0; replay 13552 checks), `make workload-test`,
  `make check`, `make sv-lint`, `make sv-format-check` (exit 0),
  `make rtl-test` (374/374, all results v3), RTL baseline 369/369 equal,
  model baseline 600/600 equal on v3, v4 identities on 1058 results (0
  problems; `empty_probe_targets` 0 everywhere, as `notify` requires). Two
  failures on the way, fixed: a comma in `dual-metrics`, and the runner
  still expecting v3. For Phase 2: an Upgrade's GrantM must carry no data
  source, or its payload and `permission_only_grants` will be wrong.
  Integration fixes (metrics status, DPI comments, `compare_modes`
  flattening of nested counters, `estimate-test` in `model-test`, manifest
  agent check, CACTI dual fallback, real headline runs of both estimate
  scripts) given to a Sonnet subagent.

- 2026-11-14 — **Phase 1 part 4 done** (Sonnet subagent): every pattern takes
  agents from `agent_count`/`cpu_agents` (per-pattern N-agent behavior in
  `workloads/generators/README.md` "Agents and roles"); per-agent-count trace
  statistics (`agent_statistics()`, including regions touched by more than
  one agent); 8 headline presets (`*-headline`, 0.7–1.3M records, 24–57 MB,
  5–11 s generate + replay at every-1000 checks) with
  `configs/workloads/workloads-headline.yml` (model-only; its directory sizes are
  placeholders, not a storage budget). Byte identity: 44 preset × seed hashes
  equal before and after; small-preset hashes are now pinned in tests.
  Test change: `test_handoff_hand_derived_counters` compares only its
  hand-counted keys now that results carry v4 counters (values unchanged).
  Commands (isolated dirs): `make workload-test` (87 OK, 2 skipped),
  `WORKLOAD_SLOW=1` (exit 0, 46 s), `make check` (47 docs, 505 links),
  `make workload-run` for all 8 headline presets and all tiny presets at 4
  and 5 agents (exit 0). Follow-up: `run_model.py` should check the
  manifest's `agents` against the run config.

- 2026-11-14 — **Phase 1 part 5 done** (Sonnet subagent): `tracking_bits`
  per row 10 (shared `directory_tables()` layout; metrics example 496/116/616
  asserted; 16 entries × 4 ways → 464), equal-budget selection by whole sets
  (scans down, since cost is not monotone in sets: S=31 costs 837 bits, S=32
  costs 832), `scripts/latency_estimate.py` (`make latency-estimate`,
  additive assumption printed, coefficient sweep, coefficients in
  `configs/experiments/latency-coefficients.yml`, all labeled assumptions),
  `scripts/cacti_estimate.py` (`make cacti-estimate`; 22 nm is native in
  CACTI 7; arrays under 64 bytes are refused, so the tiny experiment's tables
  fail and headline sizes work; fully associative needs a search port),
  `make estimate-test`. Expected test changes in `test_compare_modes.py`
  (500/118/622 → 496/116/616, pointer test removed, budget example now 3968
  bits). Commands (isolated build dirs): `test_compare_modes.py` 22 OK,
  `make estimate-test` (7 + 9 OK, real CACTI ran), `make check`,
  `make workload-test` (59 OK, 1 skipped), `make compare` on
  `mode-compare-tiny.yml` (84/84). Not yet run on a real v4 result (part 3
  pending). Follow-ups for integration: put `estimate-test` in `model-test`;
  update the metrics status paragraph; dual mode in the CACTI script needs
  table-probe counts that the model doesn't emit.

- 2026-11-14 — **Phase 1 step 2 done** (Opus subagent, resumed once after a
  usage-limit stop): runtime agent count 2–16, CPU/accelerator cache sizes,
  sets and both replacement policies (`round_robin` one pointer per set,
  `tree_plru` in heap order, numbering in protocol.md) for every cache and
  table, set-indexed lookup. New: 10 configs (`*-sets-{rr,plru,a4}`,
  `line-cache-sizes`), 5 hand-counted traces (`three-sharers-v1`,
  `{line,region,dual}-sets-conflict-v1`, `cache-sizes-v1`; walkthrough in
  `workloads/tests/README.md`; every count matched the model's first run).
  Speed at the headline size, 1M records: 13–18 s per mode at
  `--full-check-every 1000` after fixing a duplicate invariant pass in
  `replay()` and ordered maps in the full check (were 50–84 s); the small
  presets got faster too (default check 1.7–5.0 s → 0.44–0.86 s). Test
  changes: snapshot field renames (`next_slot` → `replacement.next_way[0]`),
  the reject table trimmed to the three Phase 2 options, new groups
  `tree-plru`, `sets`, `sets-traces`. Commands: `make model-test` (exit 0;
  parser 240, core 540, replay 5512, poison 2033, cfg_sv 92, dpi 6363
  checks; Python 18/18/59 OK), `make workload-test` (59 OK, 1 skipped),
  `make check` (47 docs, 496 links), `make sv-lint`, `make sv-format-check`
  (exit 0), `make rtl-test` (374/374), RTL baseline 369/369 equal, model
  baseline 600/600 equal (Claude reran it independently: 0 differences;
  `three-sharers-v1` fails on 2-agent configs as expected and is excluded).

- 2026-11-14 — **Phase 1 step 1 done** (Opus subagent): all Phase 1 spec text
  (rows 1, 2, 4, 5, 9, 10, 11, 12, 13 in configuration, trace-format,
  protocol, metrics, docs/README) and the 19 config fields at the row 11
  values in every follower (config parser, model rejects for anything not yet
  implemented, `cfg_sv` with the RTL rejects and 11 negative tests, result
  configuration, DPI, `pkg_check`/`line_trace`/`dpi_check` testbenches, the 20
  configs and `wide.yml`, `run_model.py`, `compare_modes.py`). Test changes
  were the expected kinds (field-by-field `Config` setup, 9→19 fields), plus
  `cfg_sv_test` no longer expects a package for `software` (now rejected) and
  a parser error line moved from 9 to 19. Commands: `make model-test` (exit 0;
  parser 240, core 513, replay 4140, poison 1508, cfg_sv 92, dpi 6359 checks;
  Python 18/18/59 OK), `make workload-test` (59 OK, 1 skipped), `make check`
  (47 docs, 463 links), `make sv-lint`, `make sv-format-check` (exit 0),
  `make rtl-test` (374/374, 5 min 48 s), baseline compare 600/600 model and
  369/369 RTL results equal (Claude reran the model compare: 0 differences),
  and `compare_modes.py` on `mode-compare-tiny.yml` (84/84). Two failures on
  the way, both fixed: a positional `Config` initializer in `replay_test.cc`,
  and a runner test expecting 9 fields.

- 2026-11-14 — RTL plan for 0007 drafted by an Opus subagent:
  `docs/plans/2026-11-14-realism-rtl.md` (2B.1 generated `AGENTS`, 2B.2 sets
  and replacement, 2B.3 v4 counters in RTL, 3B outline with 12 questions for
  the 0003 amendment; 8 decisions for Elliot). It ran `make check` (exit 0,
  47 documents, 451 links); nothing else. Independent Opus review the same
  day, read-only apart from the plan: 7 findings, all fixed in the plan. The
  main ones: RTL sims compile `model/src` directly (`tb/sim/vcs.mk`), so the
  RTL simulates only while the model builds and passes `make model-test`;
  CPU/accelerator cache sizes in RTL were unlisted (now decision 9); message
  cause comes from the active transaction, not the request; 3B's "proposal
  final" point now covers transactions without probes; FwdData is counted from
  the caches' channels. Verified: probe order (`lowest(probe_todo)`), the
  header stays 10 bytes for 2–16 agents, case counts (374 → 468 → 541).
  Review ran `scripts/check_docs.py` (47 documents, 461 links). Claude's
  choice on sequencing: 2A then 2B, never at once in this checkout.

- 2026-11-14 — 0007 work, baseline at `20c7b8e` (no tracked changes; Claude):
  `make env` (VCS and Verdi found), `make model-test` (exit 0, OK skipped=1,
  24 s), `make workload-test` (exit 0, OK skipped=1), `make check` (46
  documents, 443 links), `make sv-lint` and `make sv-format-check` (exit 0),
  `make rtl-test` (374/374, 203 s). Saved in the session scratchpad
  `baseline/`: the 20c7b8e `model_runner`, its JSON for every
  `workloads/tests` trace on every `configs/*.yml` (600 runs, all succeed;
  rerun with `model_baseline.sh`), the 369 `runs/rtl-test` result files, and
  the generated tiny-preset traces.

- 2026-11-14 — Elliot marked as reviewed all work that was waiting for his
  review, as the accepted base for the 0007 work (commit `20c7b8e`):
  - line RTL stage 4, and the region model and RTL;
  - dual mode (0005, model and RTL);
  - the 0006 exclusive read grant, and faster model replay;
  - the four new workload patterns, and item 21 (`spmv`, `bfs`);
  - the mode comparison and its first findings.

  The checkboxes and statuses under Now are updated.

- 2026-11-14 — Elliot committed `20c7b8e` ("dual mode updates") on
  `elliot/dev`, local only, not pushed. It holds 116 files: all source, tests,
  configs, presets, test traces, `results/mode-compare/` data, and the six
  tracked docs that changed. Untracked Markdown, `docs/style-guides/`, and
  `prompt.md` were left out by his choice.

- 2026-11-14 — Realism research: two Sonnet subagents (protocol and hardware;
  workloads and evaluation) read the repo and searched the web. Claude merged
  their tables into `IMPROVEMENTS.md` with numbered items and recommendations.
  The full reports with URLs are in the session scratchpad
  (`realism-hardware.md`, `realism-evaluation.md`). No code changed.
- 2026-11-14 — Elliot picked items and rule choices (`IMPROVEMENTS.md`).
  Claude drafted [0007](decisions/0007-realism-pass.md) (proposed) and added
  CACTI: `mk/cacti.mk`, `make cacti`, `make setup`, plus the `make help` and
  README rows. Commands:
  - `make setup`: built CACTI at commit `1ffd8dfb` under `build/tools/cacti/`;
  - a second `make cacti`: nothing to do;
  - `./cacti -infile cache.cfg` in that directory: access time 1.47 ns;
  - `make check`: 46 documents, exit 0.

  A check of the achieved bits at the headline size showed that power-of-two
  set counts would give region 83% and dual 63% of line mode's bits, so 0007
  allows any set count.
- 2026-11-14 — Item 21, real-data workloads (Sonnet subagent; Claude
  reviewed the report and reran the checks).
  - New patterns: `spmv` runs power iteration on Harwell-Boeing `west0479`;
    `bfs` searches level by level on SNAP `ca-GrQc`, the accelerator expanding
    each frontier and the CPU building the next.
  - Presets: `spmv-tiny` (1242 records), `spmv-small` (19601), `bfs-tiny`
    (8721), and `bfs-small` (34629).
  - Files: `realdata.py` (downloads pinned by SHA-256, strict parsers, 16 MiB
    cap), `spmv.py`, `bfs.py`, `dgtrace.py` (explicit write values, `read`
    returns the value), `generate.py` (the manifest's `input_data`), tests, the
    generators README, `.gitignore` (`/workloads/data/`), and `make
    workload-fetch`.
  - The SuiteSparse host returned 403, so the matrix comes from NIST Matrix
    Market.
  - Subagent results: `make workload-test` and `make model-test`, 59 OK with
    1 skip; data-dependent tests skip when the data is absent; all four
    presets replayed in line, region, and dual modes.
  - Claude added `workload-fetch` to `make setup`, made the fetch skip
    already-verified files, and reran: `make setup` exit 0, a second `make
    workload-fetch` ("already in"), `make workload-test` OK (1 skip),
    `make workload-run WORKLOAD_PRESET=spmv-small WORKLOAD_CONFIG=configs/workloads/workloads-small.yml`
    passed, and `make check` passed (46 documents).
  - Note: in both small presets every touched line is touched by both agents.
    Their trace statistics count the whole trace, so they show no exposure to
    false invalidations. The subagent made one `sed -i` edit to `realdata.py`,
    against the Edit/Write rule.

- 2026-11-13 — Mode comparison stages 1–2 and stage 3 aggregation code (Sonnet
  subagent; [plan](plans/2026-11-13-mode-comparison.md)). Generator: `TraceBuilder`
  records the lines each agent READs or WRITEs and `statistics(region_lines)`
  saves `trace_statistics` in `manifest.json` (region fields depend on the run
  config's `region_lines`; the trace does not). Presets
  `bulk_shared-small-interleave0` and `flag_queue-small-separate`. New
  `scripts/compare_modes.py`: `tracking_bits`, equal-budget capacity selection,
  experiment expansion into flat configs, parallel `run_model.py` runs
  (`--jobs`), aggregation to `results/<experiment>/` (`raw.csv`, `summary.csv`,
  `summary.md`, `run-details.json`). Experiments in `configs/experiments/`;
  `make compare` (`COMPARE_EXPERIMENT`, `COMPARE_JOBS`, `COMPARE_WORK_ROOT`,
  `COMPARE_RESULTS_ROOT`). `docs/metrics.md` now says the script computes
  `tracking_bits`. Tests: `StatisticsTest` in `test_generators.py` (hand-counted
  builder trace, region_lines, variant presets) and `scripts/test_compare_modes.py`
  (500/118/622 and 3975/3952/3946 examples, maximal capacity, expansion, aggregation
  on a fake result set), wired into `make model-test`. Commands and outcomes:
  `make workload-test` OK (43 tests, 1 skipped); `PYTHONPATH= .venv/bin/python
  scripts/test_compare_modes.py` OK (18 tests); `make model-test` exit 0 (24 s);
  `make compare COMPARE_EXPERIMENT=configs/experiments/mode-compare-tiny.yml
  COMPARE_RESULTS_ROOT=runs/compare-results COMPARE_JOBS=8`: 84 of 84 runs, 12.8 s,
  no failures; `make compare COMPARE_JOBS=12` (full experiment, 324 runs): 324 of
  324 completed, 73.0 s of model runs (76 s wall including the Make step), no
  failures; output in `results/mode-compare/`. Not run: RTL (not needed),
  `WORKLOAD_SLOW=1`. After the last doc edits: `make check` OK (44 documents, 432
  links), `make model-test` exit 0, `make workload-test` OK.
- 2026-11-13 — Faster model replay (Sonnet subagent; Elliot approved the
  comparison-only option). Profiled with gprof in a scratch build (no perf):
  `validate_snapshot` (twice per record), the per-record memory comparison
  (building a `std::set` of every line), a per-byte `require()` loop, and
  `std::string` messages. Lossless: `CoherenceModel::snapshot()` returns a const
  reference; `require()` takes `const char*`; the clean-copy check compares whole
  lines; the scoreboard checks each line once without building a set. New:
  `replay(..., full_check_every)`, `ByteScoreboard::observe(..., full_check)`,
  `CoherenceModel::apply(..., validate_state)`, `model_runner --full-check-every N`,
  `run_model.py --full-check-every` (saved as `provenance.full_check_every`),
  `make workload-run WORKLOAD_FULL_CHECK_EVERY=N`. Between full checks a record
  still checks completion, read bytes, READ literals, and its own lines plus every
  line its events name; the model's in-apply `validate_snapshot` follows the same
  interval, because it validates the state the full check validates and was 56% of
  the remaining time at N=1000. New tests: `scoreboard-touched-lines`,
  `full-check-interval` (replay_test.cc), `test_full_check_interval`. Timings on
  `workloads-small.yml`, seed 0, `model_runner` wall time, before / N=1 / N=1000:
  `handoff-small` 12.8 s / 4.4 s / 0.06 s; `bulk_shared-small` 24.8 s / 13.5 s /
  0.22 s. Result JSON at N=1 and N=1000 matched the baseline byte for byte
  (`cmp`). Commands: `make model-build`, `make model-test` (exit 0),
  `make workload-test` (38 OK, 1 skipped), `make check` (43 documents),
  `make workload-run WORKLOAD_PRESET=handoff-tiny WORKLOAD_FULL_CHECK_EVERY=7`
  (saved `full_check_every: 7`), `make rtl-test` (374 of 374 passed). Not run:
  `WORKLOAD_SLOW=1`. Nothing staged.

- 2026-11-13 — Exclusive read grant, decision 0006 (Sonnet subagent). Required
  config field `read_grant: shared | exclusive` (parser, `Config`, result
  `configuration` now 9 fields, `dgc_cfg_sv` writes `CFG_READ_GRANT_EXCLUSIVE`,
  `dgc_pkg` `READ_GRANT_EXCLUSIVE`, DPI `read_grant` field, testbenches check it,
  `run_model.py` validates it); every config file and `tb/sim/pkg_check/wide.yml`
  (set to `exclusive`) gained the field; new `configs/{line,region,dual}-exclusive.yml`.
  Model: one branch in `coherence_model.cc` (U or absent entry plus GetS plus
  exclusive: GrantM, M, {requester}); invariants needed no change. RTL: one branch
  in `decide()` of `dgc_line_dir.sv`; the cache already installs GrantM for a
  GetS and was not changed, and no SVA tied GrantS to GetS (`GrantMatch_A` allows
  both), so none changed. New traces `workloads/tests/exclusive-{private,
  read-read,read-write,read-write-read,region-collateral,dual-split}-v1.trace`;
  expected counters were worked out by hand first and written in the new
  "Exclusive read grant" section of `workloads/tests/README.md`; all 14 matched the
  model on the first run, and the RTL matches them in `make rtl-test`
  (`EXCLUSIVE_TEST_TRACES`). New tests: core groups `exclusive-line`,
  `exclusive-region`, `exclusive-dual`; replay group `exclusive-traces` (hand
  counts, plus every other directed trace on its mode's exclusive config); DPI
  group `exclusive`; `cfg_sv_test` group `read-grant`; parser tests for a
  missing field and bad words; runner tests.
  - Baseline first: `scratchpad/rg_run.py` ran `build/model/model_runner` on all
    75 directed (trace, config) pairs and tiny presets in `scripts/rtl_test.py`
    before any change (saved in the session scratchpad `rg-baseline/`), and again
    after with `read_grant: shared`: all 75 identical in every counter, mode, and
    `completed_records`; the only difference is the added `read_grant` field.
  - `make rtl-test` before the new cases (shared configs, changed RTL and
    model): 230/230, 4 min 5 s on a loaded machine; after: 365/365, 3 min 5 s. The
    135 new cases alone (`RTL_TEST_FILTER=exclusive`): 135/135 in 79 s. The 72 replays
    of existing directed traces and 21 of tiny presets on the exclusive configs use
    seed 1 only; the 42 hand-counted cases use seeds 1-3.
  - `make model-test`: exit 0 (parser 9 groups/192 checks, core 29/503, replay
    23/4116, poison 2/12310, cfg_sv 7/65, DPI 11/6349, 17 runner tests, 38 generator
    tests with 1 skipped); `make workload-test`, `make sv-lint`, `make
    sv-format-check`, `make check` (42 documents, 411 links): exit 0.
  - Not covered: the exclusive grant on the small-capacity configs (cache or
    directory replacement with a clean M line) and the `random` stress preset;
    both would need new exclusive variants of those configs.

- 2026-11-13 — Four new workload patterns (Sonnet subagent). New modules
  `sparse_gather.py`, `flag_queue.py`, `read_shared.py` and `random_stress.py`
  (pattern `random`; a file named `random.py` would shadow Python's library),
  each registered in `generate.PATTERNS`, with `-tiny` and `-small` presets.
  Tiny traces at seed 1 on `default.yml`: sparse_gather 937 records,
  flag_queue 640, read_shared 869 (seed 0), random 3476. Small traces (seed 1
  or 0, `workloads-small.yml`): sparse_gather 28817, flag_queue 33664,
  read_shared 6553, random 34542; they are generated, not replayed.
  `test_generators.py`: four tiny presets added to the replay and hash pins,
  validation cases, small-preset fit, flag_queue placement, read_shared counts
  (38 tests). `scripts/rtl_test.py` gains 45 cases (sparse_gather, flag_queue,
  read_shared on `default`, `region-default`, `dual-default`; random on
  `line-evict`, `region-evict`, `region-one-slot`, `dual-small-l`,
  `dual-small-e`, `dual-one-slot`; seeds 1–3), docstring updated; generator
  README updated. Commands: baseline `make rtl-test` before changes 185/185 in
  98 s; `make workload-test` OK (38 tests, 1 skipped slow replay);
  `make model-test` all groups PASS; `make rtl-test` 230/230 in 127 s;
  `make check` OK. No RTL/model mismatch on any new workload. Only the
  `flag_queue` `separate_control: 0` preset is in the regression.

- 2026-11-12 — Dual RTL stage 4 (Sonnet subagent). Directory SVA
  `OneTable_A` and `RegionNotEmpty_A` (checked when idle),
  `DualProbeLineScope_A`, `DualGrantLineScope_A`, `RegionProbeOrder_A`;
  `scripts/rtl_test.py` gains 72 dual cases (nine dual traces, three line
  traces on `dual-default`, four presets on three dual configs, seeds 1–3),
  with directed dual counters checked against the hand values
  (`DUAL_TEST_TRACES`, `counter_mismatch()`); review cleanups; dual status
  updated in the specs, 0003, 0005, READMEs. Subagent: `make rtl-test`
  185/185, then `RTL_TEST_FILTER=dual make rtl-test` 72/72 after doc edits;
  `make model-test`, `make sv-lint`, `make sv-format-check`, `make check`
  pass. Note: `RTL_TEST_FILTER=region` also matches `dual-region-evict`.
  Orchestrator read the new assertions and reran `make check` and `make
  sv-lint`, and reran the full `make rtl-test`: 185 of 185 passed.

- 2026-11-12 — Dual RTL stage 3, splits (same Opus subagent).
  `dgc_line_dir.sv` only: split detection and transfer flags, line entry M,
  {owner} or U, victim cause `CAUSE_SPLIT_REPLACEMENT`, presence clear and
  region free at Commit through the release path, `split` and
  `presence_transfer` pulses, `SplitUnsupported_A` removed, new in-directory
  `RegionPublishNotEarly_A` and `RegionPublishAtCommit_A`. Subagent: `make
  sim TEST=line_trace` PASS at seeds 1–3 for all nine dual traces, the three
  line traces on `dual-default.yml`, the four tiny presets on
  `dual-small-l.yml` (llm_decode seed 3: 12 splits, 11 line evictions), and
  both stage 2 scratch traces; `make rtl-test` 113/113; lint, format clean;
  `make model-test` exit 0. Orchestrator reran `dual-split-victim` on
  `dual-small-l.yml` seed 2 (PASS) and `make sv-lint`. Stage 4 note: the
  "no line in both a line entry and a presence bit" SVA must check only with
  no active transaction (a transferring split holds both until Commit).

- 2026-11-12 — Dual RTL stage 2, directory without splits (Opus subagent,
  resumed once after a usage limit). `dgc_line_dir.sv`: region table
  (`region_*_q`), same-cycle lookup with line precedence, private-region
  routing (presence bit set at Commit), owner releases, region replacement
  by a presence-scan loop over the existing probe phases; splits stop at
  `SplitUnsupported_A`. Line-release update merged into one block (line mode
  unchanged per 113/113). `dgc_line_top.sv` accepts dual (width check added);
  SVA `tx_region_routed_i` port; watchdog adds up to R region probes.
  Cache unchanged. Subagent: `make sim TEST=line_trace` PASS for
  `dual-private` (dual-default), `dual-release` (dual-one-slot), and two
  scratch no-split traces at seeds 1–3; `dual-region-evict` stops at the
  split assertion as intended; `make rtl-test` 113/113; lint, format clean;
  `make model-test` exit 0. Orchestrator reran the `dual-private` sim (PASS),
  `make sv-lint`, `make sv-format-check`. Doc follow-ups for stage 4:
  `tb/assertions/README.md` (new bind port), 0003, `tb/sim/README.md`.

- 2026-11-12 — Dual RTL stage 1, plumbing (Sonnet subagent). `dgc_pkg`:
  `DUAL_MODE`, `REGION_TABLE_ENTRIES`, `PRESENCE_W`, `cause_e`; `dir_ev_t`
  `cause` (2 bits) and per-table/split pulses; real split and per-table
  counters in `dgc_line_counters.sv`; DPI `dgc_region_entry`,
  `dgc_region_presence`, `dgc_region_pointer`, dual accepted; DPI `dual` test
  group (nine dual traces, negatives, R = 64); `line_trace_tb` region-table
  report hook (generate block reading `dut.u_dir.region_*_q`, defined in stage
  2); `pkg_check` additions; 0003 and `tb/dpi/README.md` updated.
  `dgc_line_top` still refuses dual. Subagent: `make model-dpi-test` PASS,
  `make model-test` exit 0, `make rtl-test` 113/113, `make sim` pkg_check,
  dpi_check, line_trace PASS, `make sv-lint`/`sv-format-check` clean, `make
  check` OK. Orchestrator reran `make model-test`, `make sv-lint`, and `make
  sv-format-check`. Stage 2 notes: dual watchdog budget must allow R probes
  per region replacement; `dgc_line_top` width check for
  `REGION_TABLE_ENTRIES`; release SVA uses `REGION_MODE || last_line`
  (the cache's bit is always 1 in dual).

- 2026-11-12 — Dual-model stages 0–1 (Claude orchestrating; stage 1 by an
  Opus subagent). Stage 0: `build/dual-baseline/compare.sh --save` with the
  HEAD build (37 cases), then the compare: all ok. Stage 1: `Mode::Dual` in
  `CoherenceModel` with `RegionEntry`/`dual_regions`, routing for private
  regions, owner releases by presence bit, region replacement by per-line
  ProbeI, `Event::table`, dual invariants, and core tests (`dual-private`,
  `dual-releases`, `dual-replacement`, `dual-split`, `dual-invariants`).
  Temporary: `model_runner` refuses dual before replay (`main.cc`) so the
  runner's rejection test keeps its message; stage 3 removes it. Subagent
  ran `make model-test` (exit 0), `make model` then the compare (37 ok), and
  `make rtl-test` (113/113; an earlier run was stopped on purpose after
  mid-run edits). Orchestrator reran `make model` + compare (37 ok) and
  `make model-test` (exit 0). Opus review of stage 1: no bugs; line/region
  event order byte-identical to HEAD over 180 runs; 20,000 random dual runs
  passed invariants and the scoreboard.
  Stage 2 (Opus subagent): splits (one line entry; M, {owner} if present
  else U; victim cause `SplitReplacement`; region freed when empty), events
  `Split` and `PresenceTransfer`, review fixes (presence prototype only in
  dual; replacement victim unit), more core tests (26 groups, 453 checks).
  Subagent: `make model-test` exit 0; compare 37 ok; scratch dual replay of
  15 test traces × 7 dual configs 105/105 and presets 12/12 (split victims
  seen); `make rtl-test` 113/113. Orchestrator reran `make model-test` (exit
  0) and the compare (37 ok). Stage 3: metrics.md updated first to define
  `diagnostics_v3` (per-table evictions/peaks, split counters).
  Stage 3 (Sonnet subagent): v3 in the model (metrics, result JSON accepts
  dual, `main.cc` guard removed), `run_model.py` and its tests, generator
  test, DPI test names, `dgc_line_counters.sv` (one table counted under the
  line or region names by `REGION_MODE`), `line_trace_tb.sv` (split fields
  reported as 0), `dpi_check_tb.sv`, and `workloads/tests/README.md` renames.
  Subagent: `make model-test` exit 0; scratch v3 compare
  (`scratchpad/compare_v3.py`) 37/37 with v2 counters unchanged; dual runs
  with nonzero split counters and 0 false invalidations; `make rtl-test`
  113/113; `make sv-lint` and `make sv-format-check` exit 0; `make check`
  exit 0. Orchestrator reran `make model-test` (exit 0), the v3 compare
  (37/37), and `make sv-lint` (exit 0), and read the RTL diff.
  Stage 4 (Sonnet subagent): configs `dual-default`, `dual-small-l`,
  `dual-small-e`, `dual-one-slot`; nine `workloads/tests/dual-*-v1.trace`;
  Dual mode section in `workloads/tests/README.md` (hand counts for the nine
  plus the three line traces, all 12 matching the model on the first run);
  `dual-traces` replay group (those 12 plus every region trace in dual mode,
  scoreboard passing and no false invalidations); README updates in `model/`,
  `configs/`. Subagent: `make model-test` exit 0; `make model-run` and
  `make workload-run` on dual configs succeeded; `make check` exit 0. It
  created the trace files with Bash heredocs (rule slip, files are fine).
  Orchestrator reran `make model-test` (exit 0) and `make check`, confirmed
  `rtl_test.py` lists cases explicitly (new traces do not affect it), and
  updated the dual status lines in the protocol, configuration, 0005, the
  decisions index, and the README.

- 2026-11-12 — Drafted the [dual-model plan](plans/2026-11-12-dual-model.md)
  (Claude) after reading `coherence_model.*`, `invariants.cc`, `metrics.*`,
  `result.cc`, `run_model.py`, and `build/region-baseline/compare.sh` (it
  covers only 12 line cases). Six decisions, traps, and stages 0–4. No code
  changed. `make check`: exit 0 (40 documents, 347 links).

- 2026-11-12 — 0005 accepted (Joydeep agreed) and its spec edits applied
  (Claude). `docs/protocol.md`: status; dual region entry sentence; promotion
  limited to region mode; dual releases use presence bits; dual probes are
  LINE only; capacity section with per-line ProbeI on region replacement and
  no markers; "Dual-grain split" replaced by "Dual-grain mode" (routing table,
  split steps, releases, no merging); dual safety checks; directed-case list.
  `docs/metrics.md`: status; `diagnostics_v3` for every mode once dual is
  implemented; new split counters; `split_replacement` limited to line-table
  victims of splits; dual storage formula (622 bits for the example); table
  searches counted line first (a line search, plus a region search when no
  line entry tracks the target), the accepted used-results rule restated for
  line-first routing, also in 0005's routing row.
  `docs/configuration.md`: status; any positive L is legal. 0001 notes that
  0005 supersedes its split choices; 0005 and its index line marked accepted;
  README dual sentence. `make check`: exit 0 (39 documents, 339 links).
  `make model-test`: exit 0 (33 Python tests, 1 skipped). No code changed;
  the model and RTL still implement line and region modes only.

- 2026-11-12 — 0005 row review and redraft (Claude, with Elliot). Accepted:
  Tables (shared table noted under Later), COARSE entry, Demand routing with
  same-cycle RTL lookup, Split trigger, Releases (last-line rule). Added the
  latency-rules review under Next. Read the proposal's prior work: MGD
  (Zebchuk et al., MICRO 2013; full paper from EPFL Infoscience via its
  DSpace API after the record page rate-limited, slides from microarch.org),
  Cantin et al. ISCA 2005 (RCA line count confirmed), and HSC (Power et al.,
  MICRO 2013; region-only, no split). Copies are in the session scratchpad
  only. Elliot chose MGD's split; redrafted 0005 around it: owner plus
  presence bits, always-M region permission, line-first routing, one-line
  split, per-line ProbeI on region replacement, no merging, exact
  registration, new split counters (keeping the `split_replacement` cause),
  dual storage 622 bits for the example.
  Elliot then re-reviewed and accepted every revised and new row (always-M
  region entry; dropping S/M avoids a promotion bug with overlapping line
  entries), plus `diagnostics_v3` for all modes. Updated 0005's status and its
  line in `docs/decisions/README.md`.
  Checked against the RTL: the cache promotes only on REGION-scope GrantM and
  uses `UNIT_LINES` = 1 outside region mode, so dual needs no cache change.
  `make check` after the redraft: passed (39 documents, 334 links).

- 2026-11-11 — Status check and 0005 draft (Claude). Found the region work
  committed by Elliot in `116fc2b` (2026-11-08); the Now entries above still
  say "waiting for review" until Elliot confirms which reviews are done.
  `make model-test`: exit 0 (33 Python tests, 1 skipped). `make rtl-test` not
  rerun. Wrote `docs/decisions/0005-dual-mode-acceptance.md` (proposed) and
  its index line. Recommends the 0004 last-line rule for COARSE releases
  instead of the proposed conservative retention, and coverage-only
  registration checks for dual line entries. Found while checking the
  "cache needs no changes" claim: `unit_of` (`dgc_pkg.sv`) and the model's
  `unit_base` are region-sized only in region mode, and model probes match by
  `unit_base`, not scope; 0005 lists the fix. `make check`: exit 0.

- 2026-11-08 — Staged the region work for Elliot's commit (58 files; nothing
  committed). Elliot chose: all six region configs, and only the five already
  tracked Markdown files (`README.md`, `docs/protocol.md`,
  `docs/configuration.md`, `docs/metrics.md`, `tb/sim/README.md`).
  - `git add -u -- model rtl scripts tb workloads ':(exclude)*.md'`, then the
    four renamed model files (git shows them as renames), the 12
    `workloads/tests/region-*-v1.trace` files, the six `configs/region-*.yml`,
    and the five docs. Untracked Markdown, `prompt.md`, and
    `docs/style-guides/LICENSE` left unstaged.
  - Clean-clone check: `git clone` of HEAD into the session scratchpad,
    `git diff --cached --binary | git apply --index`, `.venv` symlinked with
    `requirements.txt` backdated. `make model-test`: exit 0 (33 Python tests,
    existing slow skip). `make rtl-test`: 113/113 PASS. `make sv-lint`,
    `make sv-format-check`: PASS. `make check` not run there; it is known to
    fail on links into the unpublished docs (see Blocked).

- 2026-11-08 — Mutation test of the new release assertions (Claude, Elliot's
  request). Backed up `dgc_line_dir.sv` and `dgc_line_cache.sv` (md5), applied
  one temporary edit at a time, ran
  `make sim TEST=line_trace WAVES=0 SEED=1 SIM_CONFIG=<cfg> SIM_TRACE=<trace>`
  (license network access), restored. Every mutation was caught in-cycle:
  | Mutation | Trace / config | Fired |
  | --- | --- | --- |
  | directory ignores last_line (always removes releaser) | `region-release-v1` / `region-evict` | `FreeOnLastRelease_A` (sole holder freed) |
  | same | scratch `shared-nonlast-release.trace` / `region-evict` | `ClearBitKeepsEntry_A` |
  | last-line release clears the whole mask | `line-boundary-v1` / `region-r1-one-slot` | `FreeOnLastRelease_A` |
  | free also advances the replacement pointer | `region-release-v1` / `region-evict` | `FreeKeepsPointer_A` |
  | cache compares raw lines, not units | `region-release-v1` / `region-evict` | `ReleaseLastLine_A` |
  | cache does not exclude the victim | `region-release-v1` / `region-evict` | `ReleaseLastLine_A` |
  - The scratch trace (CPU evicts A0 while holding A1, accel shares the region)
    is the only one with a clear-bit release while another cache shares the
    region; no repository trace has it. Kept in the session scratchpad
    `mutation/` folder, not added to the repo.
  - Restore: `md5sum -c` and `cmp` against the backups: identical. The three
    traces above on unmutated RTL: PASS. The earlier "narrow gap" in
    `ReleaseLastLine_A` is not a gap: it restates the whole rule (the victim is
    always valid), so it fires whenever the bit is wrong; the "gap" case is one
    where the buggy and correct bits are equal.

- 2026-11-08 — Region RTL task 4 and final review (Claude orchestrating).
  - **Status docs** (Sonnet subagent): region mode now described as supported
    in model and RTL in README, configs/tb-sim/DPI/SVA/model READMEs,
    protocol/configuration status lines, docs and decision indexes, 0004.
    `make check`, `git diff --check`, `make model-test`, `make sv-lint`,
    `make sv-format-check`: PASS.
  - **Final independent review** (Opus subagent, whole diff against
    `/tmp/region-rtl-review/before/`): approve, no P0/P1. Verified hand-value
    transcription for all six new vectors, config mapping, unchanged 38 case
    names/filters, per-record memory-write order check, every plan review-focus
    item, `_d`/`_q`/FSM conventions, no weakened checks. Eight P2 findings.
  - **P2 fixes** (Opus subagent): cache `ReleaseLastLine_A` restated
    independently (`$countones` of valid same-unit lines including the victim);
    directory `FreeOnLastRelease_A` (replaces `FreeEmptyMask_A`: a free needs
    a last-line release from the sole holder), `FreeKeepsPointer_A` keyed on the
    valid bit falling, new `ClearBitKeepsEntry_A`; restored 0003's 2026-11-01
    grant-scope amendment with current region text after it; stale "line RTL"
    wording in metrics/README/tb-sim/`vcs.mk`/0004; SVA README lists new
    checks; trace headers match existing form; DPI README links to 0003 §5;
    removed the pkg_check `last_line` test that could not fail.
  - `make sv-lint`, `make sv-format-check`: PASS.
    `make rtl-test RTL_TEST_FILTER=release` 6/6, `RTL_TEST_FILTER=region-one`
    6/6, then `make rtl-test` 113/113 PASS (finished after the last RTL edit).
    `make model-test`: PASS (replay 3032, DPI 5483 checks; existing slow skip).
    After a trace-comment rewrap, `RTL_TEST_FILTER=requester-victim` 3/3 and
    `make model-test` PASS. Claude reran `make check` (38 documents,
    324 links) and `git diff --check`: clean. `git diff --cached`: empty.
    Logs: `/tmp/region-rtl-review/final-fix-logs/`.
  - Limitation: the new assertions passed but were not shown to fail on a
    mutated RTL. `ReleaseLastLine_A` cannot see a wrong victim exclusion when
    two or more valid siblings remain (both sides give 0).

- 2026-11-08 — Region RTL task 3: automated region regression (Opus subagent;
  Claude confirmed `runs/rtl-test/summary.json` and the comparison log).
  `scripts/rtl_test.py` adds 75 region cases to the unchanged 38: 17 directed
  replays (13 region/line traces plus 4 edge cases) at seeds 1–3, and 4 tiny
  presets on `region-default`/`region-evict` at seeds 1–3. New names are
  `directed/<trace>/<config stem>/seed<n>`; `RTL_TEST_FILTER=region` selects
  exactly the 75; summary records `mode`. New `region-reverse-dirty-v1` and
  `region-requester-victim-v1` traces, configs `region-one-entry`,
  `region-r1-one-slot`, `region-r1-evict`; fixed `region-one-slot.yml`'s stale
  header. Six more spec-derived vectors pinned in the model's `region-traces`
  group and listed in `workloads/tests/README.md`; `tb/sim/README.md` and
  `configs/README.md` updated.
  - `make model-replay-test MODEL_REPLAY_TEST_FILTER=region-traces`: PASS,
    425 checks. `make rtl-test RTL_TEST_FILTER=region`: 75/75 PASS.
  - `make rtl-test`: 113/113 PASS (copy in `/tmp/region-rtl-review/task3-rtl-test-full/`).
    `.venv/bin/python -I /tmp/region-rtl-review/task3-compare-hand.py /tmp/region-rtl-review/task3-rtl-test-full`:
    51/51 directed region results match the hand values on all 22 counters.
  - `make model-test` (existing slow-preset skip), `make sv-lint`,
    `make sv-format-check`, `make check` (38 documents, 321 links),
    `git diff --check`: PASS. No model, RTL or hand-value changes.
  - Existing substring filters now match more cases (`directed`: 60, was 9).

- 2026-11-08 — Region RTL task 2 closed (Claude orchestrating; Codex/Astra
  implemented, see the Now handoff). After the review fix (directory
  `FreeKeepsPointer_A`, `FreeEmptyMask_A`) and cache nesting-only edit, a Sonnet
  subagent reran on current source; Claude confirmed the outputs.
  - `PYTHONPATH= .venv/bin/python /tmp/region-rtl-review/run-task2-close.py`:
    17/17 directed region cases PASS at seed 1 (the 15 earlier ones plus
    `region-last-dirty-release-v1` on `region-one-slot` and
    `region-write-miss-promotion-v1` on `region-default`). Both new traces match
    all 22 hand counters in `/tmp/region-rtl-review/new-trace-hand-counts.md`.
  - `make rtl-test`: 38/38 PASS (`runs/rtl-test/summary.json`).
    `make sv-lint`, `make sv-format-check`: PASS. VCS runs used license
    network access. No repository files changed by the check.
  - Opus subagent derived counters for four edge cases from the spec only
    (no runs or results read): `/tmp/region-rtl-review/edge-hand-counts.md`.
    No spec ambiguity changes a counter. Reverse-order dirty probing is not
    visible in counters; the DPI memory-write order check covers it.

- 2026-11-08 — Region RTL task 1: region-capable DPI comparison (Sol,
  independent Astra review clean; Codex finished verification after worker
  usage limit). Appended probe scope to C/SV API and all callers; active L/E
  report sizing; ordered memory writes with byte checks; region replay and
  negative order/scope tests; decision 0003/API docs updated. RTL still line-only
  at this boundary. Existing model behavior preserved.
  - Targeted `make model-dpi-test MODEL_DPI_TEST_FILTER=region` and
    `make model-dpi-test MODEL_DPI_TEST_FILTER=probe-scope`: expected red tests
    for unsupported region, unverified write order/scope, then green.
    `make model-dpi-test`: 9 groups/5483 checks PASS.
  - Scoped format check first failed on `tb/sim/line_trace/line_trace_tb.sv`;
    `make sv-format SV_FORMAT_FILES=tb/sim/line_trace/line_trace_tb.sv` fixed it.
    `make sv-lint` and `make sv-format-check`: PASS.
  - `make model-test`: all C++ suites PASS, 15 runner tests PASS,
    33 generator tests with the existing slow-preset skip.
  - `make sim TEST=dpi_check WAVES=0` and
    `make sim TEST=line_trace WAVES=0`: PASS (VCS license-access escalation).
    Commands/logs/review are in `/tmp/region-rtl-review/task1-*`.
  - No staging, commits, or changes to model protocol logic.

- 2026-11-08 — Started authorized region RTL implementation. Saved the
  executable plan in `docs/plans/2026-11-08-region-rtl.md`, with four reviewed
  tasks and final-only user review. Preserved the starting uncommitted source
  and docs in `/tmp/region-rtl-review/before/` (`cp -a`); `git status --short`
  inspected, HEAD `fd85a972a35cd255f6e8b2be86ca8d6d96d64d4e`.
  Sol owns DPI first; Astra completed read-only controller/SVA preflight.
  Findings: directory already streams multiple dirty responses; cache needs
  ordered scan progress, coarse promotion/release logic, and explicit scan-idle
  completion checks. No new protocol decision needed. No staging or commits.
  Plan dependency/ownership scan and scratch reports in `/tmp/region-rtl-review/`.

- 2026-11-08 — Outlined the remaining region-mode implementation for Elliot.
  Read proposal, current tasks, decision 0003, and scoped cache/top/SVA/DPI and
  `scripts/rtl_test.py` code with `cat`, `sed`, and `rg`. Proposed shared
  line/region RTL: interface and checker support, directory unit addressing,
  cache region scans/promotion/releases, counters/assertions, then directed
  and synthetic regressions. Architecture is a recommendation, not an accepted
  new decision; model-only fallback remains available. No implementation,
  simulation, staging, or commit. `make check`: passed (37 documents, 303 links).

- 2026-11-08 — Region model stage 4 (Codex).
  Added `region-traces` to `model/tests/replay_test.cc`: all eight region traces
  and three existing line traces on region configs, checking all 22 shared
  counter values and the per-record byte scoreboard. Expected counts are the
  existing hand calculations, not model-generated values; no disagreements.
  - Updated current status in protocol/configuration/metrics, decision 0004,
    root/docs/config/model/test READMEs, the live simplification checklist, and
    this log. Documented exact registration in both supported modes. Fixed
    `result.hpp`'s stale line-only comment from stage 3 review.
  - Corrected stale claims: `tracking_bits` has an accepted formula but no
    implemented analysis script; region RTL/preset tests remain future work.
    The model and line RTL use `diagnostics_v2`; dual/software remain proposed.
  - `PYTHONPATH= .venv/bin/python /tmp/region-model-review/region-cases.py`:
    preserved the 11-by-22 hand expectation table in scratch JSON.
    `PYTHONPATH= .venv/bin/python /tmp/region-model-review/add-region-replay.py`:
    added static expected counters to the C++ replay suite (no runtime Markdown
    dependency).
  - `make model-replay-test MODEL_REPLAY_TEST_FILTER=region-traces`: PASS,
    275 checks. `make model-test`: PASS; parser 9/184, core 16/179,
    replay 20/2882, poison 2/12366, cfg_sv 6/63, DPI 7/5278;
    15 runner tests; 33 generator tests with one existing slow-preset skip.
  - `PYTHONPATH= .venv/bin/python /tmp/region-model-review/run-region-cases.py`:
    PASS. Executes `make model-run MODEL_CONFIG=configs/<config>.yml
    MODEL_TRACE=workloads/tests/<trace>-v1.trace MODEL_RUN_ROOT=runs/region-validation`
    for each of the 11 cases; release/table/line-evict use `region-evict`,
    the others `region-default`. Every counter matched.
    Executes `make workload-run WORKLOAD_PRESET=<preset>
    WORKLOAD_CONFIG=configs/region/region-default.yml WORKLOAD_SEED=0
    WORKLOAD_ROOT=runs/region-workloads MODEL_RUN_ROOT=runs/region-validation`
    for `handoff-tiny`, `bulk_shared-tiny`, `gemm-tiny`, `llm_decode-tiny`:
    respectively 520, 595, 965, 1017 records passed.
    Exact expanded commands and result paths: `runs/region-validation/summary.json`.
  - `make check`: PASS (37 documents, 303 links); `git diff --check`: clean;
    `git diff --cached --name-only`: empty. No RTL changes after the stage 3
    38/38 regression and lint/format pass, so no repeated simulation. Nothing
    staged, committed, or pushed.
  - Final independent Sol review: no remaining correctness, specification, or
    quality findings. Fixed two stale support statements (`config.hpp` and
    the decision index); `make model-build` passed after the comment-only
    header change. No behavioral change requiring repeat simulations/tests.
    Reviewer independently matched all eleven expected counter vectors to the
    hand tables and inspected saved run evidence. Final report is temporarily
    at `/tmp/region-model-review/final-review.md`.

- 2026-11-08 — Region model stage 3 implementation (Sol; independent Sol review
  clean). Shared C++ counter list, aligned event target, entry allocation/
  free/eviction events, collateral counters, live/peak occupancy, `diagnostics_v2`
  JSON and runner support for line/region. Line RTL reports the same counters;
  measurement signals and decision 0003 updated together. DPI stays line-only.
  - `make model-replay-test MODEL_REPLAY_TEST_FILTER=shared-metrics`: expected
    failure before implementation (missing new JSON fields), then passed.
    `make model-core-test`, `make model-replay-test`, and `make model-dpi-test`:
    targeted suites passed; DPI 7 groups/5278 checks.
  - `make model-test`: first run failed only at the generator's exact old
    counter dictionary; added independently derived zero collateral/eviction
    values and peak 2 for its two-line handoff. Rerun passed all suites,
    including 15 runner tests and 33 generator tests (one existing skip).
  - `.venv/bin/python /tmp/region-model-review/compare-old-counters.py`:
    12/12 baseline cases preserved every old counter and configuration.
  - `make rtl-test` with license-access escalation: 38/38 PASS, confirmed in
    `/tmp/region-model-review/stage3-rtl-test.log` and `runs/rtl-test/summary.json`.
  - `make sv-lint`, `make sv-format-check`, `make check`: passed; documentation
    check 37 files/304 links. Formatting was scoped to changed SV files.
  - Astra hit a usage limit during stage 3 review; a fresh Sol reviewer took
    over. The implementer also hit its limit after the checks completed; Codex
    inspected the saved logs and takes over stage 4. Nothing staged/committed.

- 2026-11-08 — Region model stage 1 (Codex with Sol implementer).
  Separate unit and target addresses; ordered full-unit probes; last-line
  release handling; exact registration and unit coverage invariants.
  - `bash build/region-baseline/compare.sh`: 12/12 PASS.
  - `make model-test`: passed all C++ suites and 14 runner tests; 33 generator
    tests with one existing slow-preset skip.
  - `make rtl-test`: initial sandbox run 0/38 due VCS license isolation;
    escalated retry passed 38/38. No protocol failures.
  - Review preparation by Astra independently confirmed all 11 region trace
    hand-count columns. Corrected plan/tasks claims about DPI memory-write
    comparison: it compares a multiset, not write order. Region core tests
    check ordered returns. Updated the live plan's superseded review gates.
  - Targeted checks: `make model-core-test MODEL_CORE_TEST_FILTER=invariants`
    failed as expected before the fix (missing exact-registration rejection);
    `make model-core-test` passed after it.
  - The first baseline invocation preceded runner relinking. Corrected with
    `g++ -std=c++17 -O2 -g -Wall -Wextra -Wpedantic -Imodel/include /tmp/region-model-review/stage1-coherence_model.cc /tmp/region-model-review/stage1-invariants.cc model/src/config.cc model/src/main.cc model/src/metrics.cc model/src/replay.cc model/src/result.cc model/src/scoreboard.cc model/src/trace.cc -o /tmp/region-model-review/stage1-model_runner`
    and `BIN=/tmp/region-model-review/stage1-model_runner bash build/region-baseline/compare.sh`:
    build exit 0, 12/12 PASS on saved stage 1 source.
  - No staging or commits. Reports and command output are in the temporary
    `/tmp/region-model-review/` scratch directory.

- 2026-11-08 — Region model stage 2 (Sol implementation, Astra review).
  Region mode uses E entries, promotes resident S siblings on GetM GrantM
  installation, and grants M on owner read misses. Added region core tests,
  kept DPI explicitly line-only, and temporarily blocked region JSON pending
  the shared counters. Astra found no correctness or quality issues in stages
  1–2. No source changes outside their scope; nothing staged.
  - `make model-core-test MODEL_CORE_TEST_FILTER=region-sharing` and
    `make model-replay-test MODEL_REPLAY_TEST_FILTER=region-json`: expected
    failures before implementation (unsupported region; missing JSON rejection).
  - `make model-core-test`: 16 groups, 179 checks passed.
  - `make model-test`: all C++ suites passed (replay 18 groups/2395 checks),
    14 runner tests passed, 33 generator tests with one existing slow-test skip.
  - `bash build/region-baseline/compare.sh` after the runner rebuild: 12/12
    byte-identical. `make rtl-test` with license-access escalation: 38/38 PASS.
  - For each `workloads/tests/region-*-v1.trace`, ran
    `build/model/model_runner --config <region config> --trace <trace>`
    through a `.venv/bin/python` subprocess loop: all eight parsed and passed
    core/byte-scoreboard replay, then exited 1 with only the intended
    `result JSON supports only line mode` error and empty stdout. Release/table
    traces used `configs/region/region-evict.yml`; others used `configs/region/region-default.yml`.
  - No SystemVerilog changed in stages 1–2; lint/format and documentation checks
    follow with stage 3. Core review and full commands: temporary
    `/tmp/region-model-review/core-report.md` and `core-review.md`.

- 2026-11-08 — Codex verified the baseline and rename (prompt step 1).
  - `bash build/region-baseline/compare.sh`: exit 0, all 12 cases PASS;
    saved baseline present, no reconstruction needed.
  - `make model-test`: exit 0; all C++ suites and 14 runner tests passed;
    33 generator tests ran with the existing slow-preset test skipped.
  - Only this task log changed. No implementation changes or staging;
    `git diff --cached --name-only` was empty. No RTL simulation required by
    step 1; stage 1 remains unstarted pending the prompt's review stop.
  - Documentation consistency review: `docs/README.md` still calls region
    rules proposed, although 0004 and the protocol accept them. Follow the
    owning specifications; correct that status with the planned status updates.
  - `make check`: passed (37 documents, 305 links). No test failures.

- 2026-11-08 — Region-model plan, stage 0 and rename stage (Claude with subagents).
  - **Baseline:** 12 result JSON files (3 line traces; 4 tiny presets on
    default and line-pressure; handoff-small) and `compare.sh`, now in
    `build/region-baseline/`. It passed 12/12 before any code change.
  - **Rename** (`mv`, not `git mv`): `LineModel` → `CoherenceModel`;
    `line_model.{hpp,cc}` → `coherence_model.{hpp,cc}`; `line_invariants.cc` →
    `invariants.cc`; `line_model_test.cc` → `coherence_model_test.cc`;
    `DirectoryEntry::line` → `base`. Also updated: includes, `model.mk`, the DPI
    adapter and its test, current docs including the simplification plan's links,
    and the comments in `dgc_line_cache.sv:7` and `dgc_line_dir.sv:7` (with
    Elliot's approval). The only output text change: "CoherenceModel supports
    only line mode."
  - **Checks**, run by the implementer and again by an independent verifier:
    `make model-test`, `compare.sh` 12/12, `make model-only-test`,
    `make rtl-test` 38/38, `make check` (36 documents, 305 links),
    `git diff --check`, all passing. After the RTL comment fix: `make sv-lint`,
    `make sv-format-check`, `make sim TEST=line_trace WAVES=0`, all passing.
  - **Hand-calculator** (spec only): the two region configs, eight region traces,
    and the README's Region mode section. Its spec questions led to
    `metrics.md` stating the subset relations and naming `peak_entries_live`, and
    `protocol.md` stating that promotion covers a write miss.
    `directory_evictions` counts reused valid entries only.
  - **Left for stage 1:** `find_directory(line)` and `probe(..., line, ...)` take
    a unit base. 0003 still says `LineModel`; it is historical text.

- 2026-11-08 — `AGENTS.md` (Elliot): agents never mention missed deadlines,
  schedule slips, or milestone risk. Removed "so the milestone will slip" from
  the 11/09 item here. `make check` run after.

- 2026-11-08 — Drafted `docs/plans/2026-11-08-region-model.md` (not yet approved).
  Read `line_model.{hpp,cc}`, `metrics.cc`, `result.cc`, `run_model.py`,
  `dgc_dpi.cc`, `rtl_test.py`. Findings used in the plan: the DPI adapter requires
  the RTL to report every `Counters` field (`static_assert`), so new counters need
  line RTL changes in the same stage; `dgc_line_top.sv` already rejects non-line
  modes; `result.cc` and `run_model.py` hardcode mode `line`. `make check`:
  36 documents, 285 links. No code changed; nothing staged.

- 2026-11-08 — Region-only rules accepted (Elliot). Reviewed one topic at a time
  (region entry, region-wide probes, upgrade promotion, missing lines, releases,
  table capacity, metrics, verification). All approved as written or with wording
  fixes, except releases, changed to carry a "last line in region" bit. Elliot
  confirmed the write-up, including the bit scoped to region mode, the line mode
  = R = 1 wording, the added directed test, and leaving the `measurement_scope`
  name open. Decisions and alternatives are in 0004. New `docs/decisions/0004-region-mode-acceptance.md` and
  its index entry. `protocol.md`: status, promotion exception, last-line release
  rule (scoped to region mode; line mode is R = 1; dual coarse releases still
  proposed), PutS/PutM field, "M, clean" wording, "U / absent" note, pointer not
  moved on free, exact-registration safety check, probe-scope assertion wording.
  `metrics.md`: status for the four accepted counters and `tracking_bits`, the
  shared counter set (accepted, not implemented), one peak for one table.
  `configuration.md`: status. No 0003, RTL, or model changes. Directed test 6
  gained the case found while writing it up: evicting a region's only line
  to make room for another line of it frees and then reallocates the entry. Correction to
  topic 7: "unimplemented counters are absent" is only a `metrics.hpp` comment,
  not `metrics.md`. Checks: `make check` (35 documents, 275 links),
  `git diff --check docs/` clean, `make model-test` exit 0 (model rebuilt).
  Nothing staged (Markdown only).

- 2026-11-08 — Faster scoreboard memory comparison (Elliot chose option A over a
  check-less-often option). `ByteScoreboard::expected_` is now keyed by line
  (`std::map<line, Bytes>`) instead of by byte; `compare_memory` compares each
  line with one vector `==` and scans bytes only on a mismatch, so it reports the
  same lowest differing byte. A written line stays tracked even if it returns to
  zero, which checks at least the same lines as before. Same checks on every
  record. Files: `model/src/scoreboard.cc`, `model/include/dgc/scoreboard.hpp`.
  No docs changed (they describe what is checked, not the storage). Staged both
  source files at Elliot's request (`git add`); not committed.
  - **Speed:** `build/model/model_runner --config configs/workloads/workloads-small.yml --trace <handoff-small trace>`:
    11.6 s (was 92 s). Its JSON is byte-identical (`cmp`) to the old code's output
    on the same trace.
  - **Passed:** `make model-test` (replay tests 17 groups, 2393 checks, including
    every injected "architectural memory" corruption; dpi tests 3918 checks),
    `make model-only-test`, `make rtl-test` (38/38).
  - **Profile after:** a scratch `-pg` build shows no single dominant cost
    (`compare_memory` 33%, `validate_snapshot` 23%, line-set insertion 23% of
    profiled time); see the replay item under Blocked.

- 2026-11-08 — Profiled model replay (Elliot asked about a speed option). No
  repository source changed; nothing staged. In the session scratchpad:
  `make workload-gen WORKLOAD_PRESET=handoff-small WORKLOAD_CONFIG=configs/workloads/workloads-small.yml WORKLOAD_ROOT=<scratchpad>/wl`
  (40,979-line trace); a `-pg` copy built with `g++ -std=c++17 -O2 -g -pg -Imodel/include model/src/*.cc -lstdc++fs`;
  replay took 1 min 41 s with profiling on. `gprof -b -p`: `compare_memory` 88% self,
  plus 8.5% in the `std::set` line insertions it does; `validate_snapshot` 1.4%
  (called twice per record); `snapshot()` copies under 1%. The cost is the
  per-byte `std::map` lookups across every touched line on every record.

- 2026-11-08 — Repository status review for Elliot. No source changed; nothing staged.
  - **Commit done:** Elliot committed the 2026-11-05 set as 5e78428 (94 files,
    including `configs/default.yml`, `mk/verible.mk`, `extra-tops`, the test
    traces). Removed the "Commit the working tree" item from Now. Worktrees now
    start from current source; the 19 untracked Markdown files are still absent there.
  - **Passed:** `make check` (34 documents, 267 links; working tree only, since a
    clean clone still lacks the unpublished Markdown), `make model-only-test`
    (exit 0, 20 s; generator tests 33, 1 skipped), `make rtl-test` (38/38, 25 s),
    `make sv-lint`, `make sv-format-check`. `make env`: vcs and verdi found.
  - **Rechecked:** the two 11-05 findings (`line_trace.f` "plan stage 3"
    comment, probe-order comment in `dgc_dpi.hpp`) no longer hold.
  - **Found:** the model parses `region`/`dual`/`software` but implements only
    line mode; RTL is line-only. The 11/09 region milestone is blocked on
    accepting the region rules (see Blocked).

- 2026-11-05 — Tested a proposed next commit for Elliot on a scratch clone of `HEAD`:
  all 89 tracked changes plus `configs/default.yml`, `mk/verible.mk`,
  `tb/sim/line_trace/`, and the three `workloads/tests/*.trace` files. Nothing
  staged; `.gitignore` unchanged.
  - **Passed:** `make model-only-test` (exit 0; generator tests 33, 1 skipped),
    `make sim TEST=line_trace WAVES=0`, `make rtl-test` (38/38), `make sv-lint`,
    and `make sv-format-check`.
  - **Failed:** `make check`: 17 links into the 26 unpublished Markdown files. With
    those added it passes (34 documents, 267 links).
  - **Setup failures:** with `.venv` symlinked, Make tried to rebuild it because the
    clone's `requirements.txt` was newer. Backdating that file in the clone fixed it.
  - **Other change seen:** `prompt.md` disappeared from the checkout during this
    session; this session did not delete it. `claude` and `codex` sessions were running.
  - **Staged at Elliot's request:** that same set, after `diff -rq` against the clone
    found no differences apart from this file. `git add -u` and `git add` of the new
    files: 93 entries. Then added `/.claude/` to `.gitignore` and staged it (Elliot).
    Not committed.

- 2026-11-05 — Strengthened `AGENTS.md` readability guidance (Elliot): plain words
  in code, docs, and replies; concise explanations; descriptive names; one home
  per rule; no additions for hypothetical needs. Consistency review,
  `make check`, and `git diff --check`: passed. Documentation only; no tests or
  simulation needed. Nothing staged.

- 2026-11-05 — Simplified names and explanations (Elliot's request). Renamed
  `workloads/fixtures/` to `workloads/tests/` and `line_fixture` to `line_trace`,
  including Make defaults, regression cases, test groups, module names, and links.
  Expanded directory fields (`replacement`, `probe_invalidate`, `grant_modified`)
  and their counter connections. Replaced abstract wording in current docs and
  comments, explained necessary coherence terms, removed repeated run-recording
  instructions, and corrected the DPI comparison-order description. Result JSON
  fields and protocol behavior are unchanged; past log commands keep their names.
  The live simplification plan reflects the completed items. Nothing staged.
  - **Guidance:** web search, then Google's [jargon guidance](https://developers.google.com/style/jargon)
    and [documentation advice](https://google.github.io/styleguide/docguide/best_practices.html),
    plus Fowler's [YAGNI](https://martinfowler.com/bliki/Yagni.html). Favor specific
    words, one home for each rule, and changes needed by current behavior.
  - **Checks:** `make model-replay-test`: 17 groups, 2393 checks passed.
    `make model-test`: all C++ groups and 14 runner tests passed; 33 generator
    tests ran with the existing slow-preset test skipped. `make workload-test`
    after the final test-constant rename: same result.
    `make model-run workload-run WORKLOAD_PRESET=gemm-tiny`: both runs succeeded.
    `make sim TEST=line_trace WAVES=0`: PASS, 7 records.
    `make rtl-test`: 38/38 PASS. VCS required network access to the license server.
    `make sv-lint`, `make sv-format-check`, `make help`, and `make check`: passed.
    Python comparisons against a pre-edit copy verified that RTL changes are
    names/comments/spacing only and all three traces retain identical operations.
  - **Failures fixed:** the first VCS attempt could not obtain a license; the
    network-enabled retry caught an unrenamed `dir_ev_t.repl` field. Renamed it
    and its consumers together. Formatting then flagged `dgc_pkg.sv`;
    `make sv-format SV_FORMAT_FILES=rtl/common/dgc_pkg.sv` fixed it.
    One editing script stopped at an exact-text mismatch in `line_trace.f`;
    corrected that comment separately. An early read used `workloads/tests/`
    before the rename and reported it missing. No source was lost.
  - **Review:** scoped searches, pre-edit diff, and `git diff --check`; no new
    dependencies, abstractions, or tests. Backups and the session diff are under
    `/tmp/ee544-readability-before/` and `/tmp/ee544-readability.diff` (temporary).

- 2026-11-05 — Copied the lowRISC style guides into `docs/style-guides/` (Elliot):
  both guides, `README.md` and `LICENSE` from `/home/enorman/lowrisc-style-guides`
  (9c15ff5), without `.git`. `AGENTS.md` now tells agents to follow the local copies
  when writing RTL and testbench code; `docs/README.md` links them. `cmp` on all four
  files: identical. `make check`: 35 documents, 264 links. No SystemVerilog changed;
  no simulation. Nothing staged.

- 2026-11-05 — Reorganized agent instructions and docs, from Elliot's `prompt.md`.
  Documentation only; no source changed. Nothing staged.
  - **Changed:** `AGENTS.md` (principles, comments, documentation, concurrent
    agents; "Working commands" replaced by `make help`); `docs/README.md` (grouped
    index, where information goes, change-together table); `README.md`.
  - **Elliot's decision:** agents keep recording everything they do here. The
    "no permanent histories" rule applies to every other document.
  - **Not added:** `CLAUDE.md` (Claude Code 2.1.319 loads `AGENTS.md` when none
    exists) and an architecture file (existing docs cover it; the gap was the
    change-together table).
  - **Moved unchanged:** 7 Done entries and all Notes to the task log, renamed
    `2026-10-to-2026-11-05.md`, with the one orphan Blocked sentence. Facts without
    a home went to `tb/sim/README.md`, `model/tests/README.md`,
    `model/include/README.md`, `README.md` and `AGENTS.md`.
  - **Checks:** `make check`: 32 documents, 259 links. `diff` against a scratchpad
    backup: moved text identical except one relative link. `git status --short`:
    unchanged from the start. `git diff --check` on the edited tracked docs: clean.
    `make help` and `make -n` on 13 documented targets: exit 0. `make model-test`:
    exit 0, 3.8 s. `make sim TEST=smoke WAVES=0`: PASS; its
    `build/vcs/smoke/csrc/Makefile` confirms `CFLAGS=-w`.
  - **Not run:** a Codex session, so its loading of `AGENTS.md` is unconfirmed.
    `make rtl-test` skipped; no RTL changed.
  - **Also changed:** fixed the `AGENTS.md#tasksmd` anchor in the simplification
    plan, the preset-timing pointer in `workloads/generators/README.md`, and an
    outdated "RTL interface undecided" line in Claude's private memory.
  - **Exception and restore copy:** the log rename used shell `mv`, an exception to
    the Edit/Write preference. The old name `2026-10-to-2026-11-03.md` is gone, and
    git has no record of it because the file is untracked. Pre-edit copies are in
    `/tmp/claude-1258275/-home-enorman-ee544/0c5a2dfb-2b6e-4150-8ade-9f4e378c84e5/scratchpad/backup`,
    which is temporary.
  - **Found, not changed:** `tb/sim/line_fixture/line_fixture.f:1` says "plan stage
    3", against the new comment rule. `tb/dpi/dgc_dpi.hpp` says probes are compared
    first, but `dgc_dpi.cc` compares read data first.

- 2026-11-05 — Inspected `build/` (336 MiB) and `runs/` (61 MiB) for Elliot;
  deleted and staged nothing. `du -h --max-depth=2 build runs`, scoped `find`,
  `rg`, and `git ls-files build runs`: generated builds, test/run artifacts,
  no tracked files. Four alternate model builds total about 173 MiB and are
  disposable. `cmp -s build/claude-settings.local.json .claude/settings.local.json`:
  exit 0 (duplicate backup). `make -n clean`: would remove both directories.
  Keep desired run evidence before cleaning; per-run binary copies are intentional.

- 2026-11-05 — Moved Markdown out of the top level (Elliot): `TASKS.md` to
  `docs/tasks.md`, `PROPOSAL.md` to `docs/proposal.md`, and `REFACTOR.md` to
  `docs/plans/2026-11-03-repository-simplification.md`. Deleted `report/`;
  create it when writing starts. Older entries keep the old file names as prose.
  `make check`: 31 documents, 188 links. `make model-test`: exit 0 (0002 is a
  model build input, so it rebuilt). No simulation; no RTL changed. Nothing staged.

- 2026-11-05 — Renamed the check that builds the model with VCS paths hidden from
  "no-VCS" to "model-only" (Elliot), so its build directory is now
  `build/model-only`. Older log entries keep the name they ran under. Elliot also
  ran `make clean`, so `build/` and `runs/` start empty.
  Then added `make model-only-test` (Elliot), which runs `model-test` with those
  overrides. From a removed `build/model-only`: exit 0, 19 s, every suite passed,
  and no compile used `build/model/`. Rerun: exit 0. `make env` with the same
  overrides shows vcs and verdi MISSING. `make check`: pass. Nothing staged.

- [x] 10/26 done bar: the model passes the producer/consumer trace in line mode
  (**met**, model-only, 2026-10-26). Line RTL compiles and runs it with a
  data scoreboard: **met 2026-11-01** (`make sim TEST=line_trace`, plan
  stage 3), reviewed by Elliot 2026-11-14.
- [x] 11/09 milestone: region-only mode with verification and metric counters.
  Rules accepted 2026-11-08 ([0004](decisions/0004-region-mode-acceptance.md));
  region model and region RTL complete and verified (113/113 `make rtl-test`),
  reviewed by Elliot 2026-11-14.
  1. [Region-model plan](plans/2026-11-08-region-model.md): approved 2026-11-08
     with all five recommendations (generalize; rename to `CoherenceModel` as its
     own stage; allocate/free/evict events; counter list once inside stage 3;
     scope `diagnostics_v2`). Implemented with independent subagent review.
  2. Region RTL was implemented ([plan](plans/2026-11-08-region-rtl.md)), so
     the model-only fallback is not needed for region mode.

Older entries are in the [task log](task-log/2026-10-to-2026-11-05.md).

## Notes

Durable findings live in the document that owns the subject; see
[where information goes](README.md#where-information-goes).

- Subagent models, token use and lessons: `docs/subagents.md` (local only,
  never committed).

- Saved material outside the repository (`~/claude-scratch/ee544/`):
  `reference/baseline/` (20c7b8e model results and RTL baseline),
  `reference/rtl-runs/` (saved full RTL runs, newest `round3-955/`);
  `scripts/compare_results.py` (RTL results vs a baseline, e.g.
  `--allow-scope diagnostics_v4`), `scripts/compare_cycles.py` (per-record
  cycles between two runs), `scripts/model_baseline.sh` (every test trace on
  every config); `reports/` (round-3 briefs and reports, novelty research,
  docs audit); `spikes/` (Valgrind and aliasing spikes).
