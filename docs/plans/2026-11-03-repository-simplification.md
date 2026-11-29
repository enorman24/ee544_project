# Repository simplification plan

Status: **proposed 2026-11-03; partly done, and the checkboxes are current.**
Elliot decides which of the remaining sections go ahead. Current state and the
work log stay in [docs/tasks.md](../tasks.md), and the contracts in
[docs/](../README.md) still define behavior.

## Goal

Make the repository easier to read without changing the protocol, the
verification strength, or any proposal deliverable. The protocol code is already
compact ([coherence_model.cc](../../model/src/coherence_model.cc) is 265 lines and
[dgc_line_dir.sv](../../rtl/directory/dgc_line_dir.sv) is 407). Most of the reading
burden is process, repetition, and defensive layers around it, so that is what
this plan cuts.

Line numbers and counts below were measured on 2026-11-03 and may drift.

Baseline on that date, on `elliot/dev` with the working tree as it stood:

| Command | Outcome |
| --- | --- |
| `make model-test` | Exit 0 |
| `make rtl-test` | 38 of 38 PASS |
| `make check` | Pass, 42 documents, 175 links |

## Decisions needed

Decided by Elliot on 2026-11-15 (the Decision column). Items 2 and 3 wait
until the owner-bypass model work is finished with `model/` and `configs/`.

| # | Question | Decision | Blocks |
| --- | --- | --- | --- |
| 1 | Reduce provenance so a run no longer keeps its exact binary, relying on the recorded revision and a source hash? | No: `make compare` now keeps one shared binary copy per experiment, which fixed the disk cost and keeps runs exactly reproducible | Section 2 |
| 2 | Make run configurations ASCII-only? | Yes. Changes accepted text in [configuration.md](../configuration.md) | Section 3 |
| 3 | Remove model poisoning and its allocation-failure test? A failed run still stops with an error; only out-of-memory coverage is lost | Yes | Section 3 |
| 4 | Retire `dpi_check` and `pkg_check` if `line_trace` catches their bugs? | No, keep both: `pkg_check` compares config fields across C++ and SystemVerilog, which new fields keep changing | Section 5 |

## Order of work

1. Section 1, documentation. No code risk and the biggest readability gain.
2. Section 3, C++ model.
3. Section 4, RTL. Finish before region-mode work (due 11/09), or the
   duplication gets copied into it.
4. Sections 2 and 5, build, provenance, and test retirement. These change the
   most and depend on the decisions above.

Do one section at a time, so each can be reviewed separately.

## 1. Documentation

- [x] Move the Done log from [TASKS.md](../tasks.md) (967 lines, about 840 of them
  Done) to `docs/task-log/`, as [AGENTS.md](../../AGENTS.md#tasks) already asks.
- [ ] Reduce the 25 READMEs (962 lines) to about 6: root, `docs/`, `model/`,
  `tb/sim/`, test traces, and generators. Merge useful content upward first.
  Partly done 2026-11-05: 15 remain.
- [ ] Move finished work to `docs/archive/`: `docs/plans/` (1,219 lines; renamed
  from `docs/superpowers/plans/` on 2026-11-05). `docs/oct19-review.md` and
  `prompt.md` were deleted on 2026-11-05.
- [x] Fix stale status text and cut status history from the top of specifications.
  The README, `trace-format.md`, `configuration.md` and `docs/README.md` were
  fixed on 2026-11-05. The readability cleanup also simplified `protocol.md` and
  `metrics.md` status text and corrected the comparison order in
  [dgc_dpi.hpp](../../tb/dpi/dgc_dpi.hpp): read data is checked before probes.
- [x] Remove `tb/scoreboard/` and `tb/tests/`, which hold no code. The scoreboard
  is [scoreboard.cc](../../model/src/scoreboard.cc) with the
  [DPI adapter](../../tb/dpi/dgc_dpi.cc), and the directed tests are the
  [test traces](../../workloads/tests/README.md).
- [x] Delete `.keep` files where the directory has other tracked files. Keep
  `results/.keep` and `report/.keep` until the Markdown publishing decision,
  because their READMEs are untracked and the directories would vanish from a
  clone.

Cautions:
- Most of this Markdown is untracked, so a deletion can't be undone with git.
  Move files rather than delete them.
- Moved files have inbound links, for example from `metrics.md` to the line-model
  plan. `make check` finds the broken ones.
- [results/README.md](../../results/README.md) holds provenance requirements linked
  from `metrics.md`. Keep it.

Verify with `make check` and a consistency read. No simulation is needed.

## 2. Build and provenance

Needs decision 1 for the provenance items.

- [ ] Replace the hashed build stamp in [model.mk](../../model/model.mk) with `-MMD -MP`
  dependency files. Five docs are listed as build inputs today, so the code won't
  build without them, and editing one forces a model rebuild. Trade-off: a
  compiler flag change would need `make clean`.
- [ ] Shrink the provenance stack: [model_build_info.py](../../scripts/model_build_info.py),
  [run_model.py](../../scripts/run_model.py), and
  [test_model_runner.py](../../scripts/test_model_runner.py) total 770 lines. Estimated
  target: about 250.
  - Keep what `metrics.md` requires: mode, backend, trace and config hashes,
    complete configuration, generator and seed, invocation, tool versions, source
    revision, and a source fingerprint.
  - Keep `synthetic: true` enforcement and the checks that bind a manifest to its
    trace: hash, line size, agent count, and record counts.
  - Drop the per-run binary copy (a Blocked item, 4.4 MB per run), the
    re-validation of the C++ JSON schema, the separate build-input manifest, and
    most manifest field-type checks.
- [ ] Drop the exported `DGC_*` variables in `model.mk` and
  [workloads.mk](../../workloads/workloads.mk). They exist so paths can contain spaces,
  but [vcs.mk](../../tb/sim/vcs.mk) already forbids spaces. Remove the matching test.
- [ ] Use one pattern rule for the C++ test binaries, and select one suite with
  something like `make model-test SUITE=core`.
- [ ] Remove `make line-rtl-test`. `make rtl-test RTL_TEST_FILTER=directed` runs
  the same test traces across seeds. Update `make help` and the docs.

Keep the stale-simulator rules in `vcs.mk`. They work around real VCS behavior
recorded in TASKS.md.

Verify with `make model-test`, `make model-run`, `make workload-run`, and a
scratch clone. Also confirm that editing a header rebuilds the model and that
editing a doc doesn't.

## 3. C++ model

Needs decisions 2 and 3 for the first two items.

- [ ] Make configs ASCII-only. `validate_utf8_line` in
  [input.hpp](../../model/src/input.hpp) is 33 lines that only validate comments. No
  config or trace in the repo uses non-ASCII, and
  [trace.cc](../../model/src/trace.cc) already requires ASCII. One shared check replaces
  both and removes the hidden-key problem the current code guards against. Update
  `configuration.md` and the parser `encoding` test group.
- [ ] Remove model poisoning: `failed_` in
  [coherence_model.cc](../../model/src/coherence_model.cc), and
  [poison_test.cc](../../model/tests/poison_test.cc) (248 lines, replaces global
  `operator new`). After any error, `main` exits and the DPI adapter's failure is
  sticky. Keep the context added to error messages.
- [ ] Stop repeating validation (`validate_config` and the mode guards were
  reduced on 2026-11-05):
  - `validate_snapshot` runs twice per record, in `apply` and in
    `ByteScoreboard::observe`. Keep one;
  - `replay()` re-validates records the parser already checked. Keep the
    all-or-nothing guarantee for typed test callers some other way, or test it at
    the parser.
- [ ] Have `CoherenceModel::snapshot()` return a const reference, not a copy of all
  memory per record. This probably helps the slow-replay Blocked item without
  weakening any check, but it hasn't been profiled. Measure `handoff-small` before
  and after. This is separate from the open question of comparing fewer lines,
  which trades verification strength and stays Elliot's call.
- [ ] Remove `DataSource` and `Event::data_source`. Only tests read them, and
  data-by-source counters are deferred until forwarding (0003 resolved question 8).
- [ ] Share duplicated code: `hex` ([scoreboard.cc](../../model/src/scoreboard.cc),
  [dgc_dpi.cc](../../tb/dpi/dgc_dpi.cc)), `parse_file` ([main.cc](../../model/src/main.cc),
  `dgc_dpi.cc`), and the `check` helper defined in all six C++ test files.
- [x] Define the counter list once on the C++ side. `metrics.hpp` supplies the
  fields, result JSON, and DPI mapping. SystemVerilog and Python reporting
  lists are checked by the integration tests.

Verify with `make model-test` and `make model-only-test`. Then run
`make rtl-test`, because the adapter links the model.

## 4. RTL

These change timing by a cycle in some cases, but not behavior at the completion
boundary, which is what the model comparison checks. No latency metric exists
yet. Recheck the cycle-dependent watchdog bound in `line_trace_tb.sv`.

- [ ] Add one release phase in
  [dgc_line_dir.sv](../../rtl/directory/dgc_line_dir.sv). The mask-clearing block appears
  at lines 300 and 369. A single `PH_RELEASE`, reached from `PH_IDLE` for PutS and
  from `PH_MEMACK` for PutM, removes that copy and the `tx.phase == PH_IDLE` mux in
  `rel_mask`.
- [ ] Merge the two directory-miss paths. Allocation is written out at lines 309
  and 337. Treat every miss as "probe the chosen slot's holders, then allocate". An
  invalid slot has an empty mask, so it sends no probes. `dec_acc` then handles
  only hits.
- [ ] Remove `tx.valid`, which always equals `tx.phase != PH_IDLE`. It is also
  read by the SVA bind and by `check_idle` in the testbench.
- [x] Remove `id_exhausted` and `a_id_not_exhausted` from
  [dgc_line_cache.sv](../../rtl/cache/dgc_line_cache.sv). Done 2026-11-05, and IDs now
  wrap.

Verify with `make rtl-test`, then re-run a mutation check on the changed logic:
for example, skip the release's mask update, skip the victim's probes, and skip
the allocation. The earlier mutation scripts were in session scratchpads and may
be gone; TASKS.md describes the mutants.

## 5. Testbench

Needs decision 4 for the second item.

- [ ] Retire `smoke`. `line_trace` exercises the whole flow. It is the only test
  not linked to the model, so the `uses-model` marker and the `ifneq` branch in
  `vcs.mk` can go too, if every remaining test links the model. Change the default
  `TEST` in `vcs.mk` and update `rtl_test.py`.
- [ ] Retire `dpi_check`, and possibly `pkg_check`, if `line_trace` still catches
  their bugs. Before removing them, in a scratch copy, re-run the mutants they
  caught and confirm `line_trace` or `make model-dpi-test` fails: swapped DPI
  arguments, a narrowed line-width import, a C++/SV enum mismatch, and a config
  field swap under `wide.yml`. If a mutant survives, keep that check.
- [ ] If `pkg_check` stays, move the 11 `expect_field` calls into one shared
  function, since `line_trace_tb.sv` repeats them.
- [x] Rename `line_fixture` to `line_trace`: it runs both hand-written and
  generated traces. Hand-written traces now live under `workloads/tests/`.
- [ ] Rename `tb/agents/`, which holds only a memory model.

Verify with `make rtl-test`, and update its expected case count in the docs.

## What stays

These are the project's core or its stated requirements:

- The RTL-to-model comparison after every record
- The byte scoreboard, and `validate_snapshot` once per record
- All SVA, including checks of the same message from both the cache and directory
  sides, because SVA is a proposal deliverable and catches bugs between records
- One trace parser and one config parser, with their rejection tests
- The generator's handoff checker and `synthetic: true` labeling
- Seeds and `repro.trace` in [rtl_test.py](../../scripts/rtl_test.py)
- `scope` and `SCOPE_REGION`, which region mode needs next

## Rules for doing this work

- Follow [AGENTS.md](../../AGENTS.md): log commands and outcomes in TASKS.md, and report
  failures and skipped checks.
- Behavior must not change at the completion boundary. Don't edit hand-derived
  test-trace counters to make a test pass.
- Amend a contract in the same change as any code that departs from it.
- Agents stage only with `git add`, never commit or push, and don't stage Markdown
  unless Elliot names the files.
