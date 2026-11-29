# Region-Only Model Implementation Plan

Status: approved by Elliot 2026-11-08 with every recommendation below. Rules:
[protocol](../protocol.md) and [metrics](../metrics.md), accepted for region mode
in [0004](../decisions/0004-region-mode-acceptance.md). **Elliot reviews the
completed implementation; intermediate review gates are superseded.** Log exact commands and outcomes in
[tasks](../tasks.md).

## Goal

Run region-only mode in the C++ model with the shared counter set, verified by
the byte scoreboard, the invariants, and hand-written test traces. Line mode
must not change behavior. Region RTL, dual, and software are outside this plan;
choose between region RTL and the model-only fallback after stage 4.

## Approach

Generalize the existing model rather than add a separate region path. The
code already works on one tracked unit per directory entry. Line mode becomes
the case R = 1: the unit is the line, a unit probe finds at most one line, and
the last-line bit is always set. One copy of the transition logic keeps line
and region from drifting apart, and the line regression checks the
generalization.

## Decisions needed

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | Generalize the model, or add a separate region path? | Generalize (above) |
| 2 | Rename `LineModel`, `line_model.*`, `line_invariants.cc`, and `DirectoryEntry::line`, which will describe region entries too? | Yes: `CoherenceModel`, `coherence_model.*`, `invariants.cc`, `DirectoryEntry::base`. One mechanical stage with no behavior change, before stage 1 |
| 3 | How to count peak occupancy and evictions? | New logical events (entry allocated, freed, evicted), following the rule that each counter has one event source; the RTL counts the same events. Sampling the snapshot also works: a record has at most one free (its release) before at most one allocation, and replacement is one-for-one, so record boundaries see the true peak. But it splits counting across two inputs |
| 4 | Which [simplification](2026-11-03-repository-simplification.md) section 3 items to do first? | Only "define the counter list once (C++ side)", inside stage 3, which edits every counter list anyway. Defer the rest |
| 5 | Name of the new `measurement_scope` | Needed before stage 3; suggested `diagnostics_v2` |

## Stage 0: baseline

Before changing code, save model result JSON in the session scratchpad for every
case `make rtl-test` replays: the three test traces on their configs, and the
four tiny presets (default config, seed 0) on `default.yml` and
`line-pressure.yml`. Add `handoff-small` on `workloads-small.yml`. Stages 1–2 must
reproduce these files exactly (`cmp`).

## Stage 1: tracked-unit refactor, line behavior unchanged

The tracked unit is the address with its low log2(B·R) bits cleared; in this
stage only line mode runs, so R is 1. Traps a mechanical edit would miss:

- **Two addresses per transaction.** `Transaction::line` is both the directory
  key (`allocate_directory`, the replacement victim) and the target line
  (`memory_read`, grant installation). Keep both: the unit and the target line.
- **Probe order.** `probe()` uses `find_cache`, which finds one slot. A unit probe
  must handle every matching slot in address order (protocol), because the
  protocol requires dirty returns in address order. Slots are not in address
  order; the existing DPI memory-write comparison is a multiset comparison.
- **Event addresses.** ProbeS, ProbeI, and ProbeDone carry the unit base;
  ProbeData, Invalidate, Downgrade, and writebacks carry the actual line.
- **Release.** Compute the last-line bit while the victim is still valid, and
  exclude the victim. Clear: entry unchanged. Set: remove the agent; free the
  entry if the mask is empty. Freeing does not move the pointer.
- **Invariants.** Key coverage by unit, and add exact registration (every agent
  in a mask holds a line of the unit) in **both** modes. It should already hold
  in line mode. If a line trace fails it, stop and report.

Pass: stage 0 files identical; `make model-test`; `make rtl-test` 38/38.

## Stage 2: region behavior

- Accept `Mode::Region`. The directory has E slots in region mode, L in line mode
  (`reset()`, `validate_snapshot`).
- **Promotion:** on GrantM for a unit the requester held in S, change its other S
  lines in the unit to M, clean. Only on the GetM path; at grant installation,
  before the access.
- **Owner miss:** the existing "M owner without data" branch grants M for GetS;
  check that it applies per unit.
- The JSON writer and `run_model.py` refuse region mode until stage 3 adds its
  measurement scope, so no region result carries the line scope.
- Core tests in `line_model_test.cc` (or its renamed file) for each region rule,
  checked through events and snapshots.

Pass: stage 0 files still identical; `make model-test`; `make rtl-test` 38/38.

## Stage 3: shared counter set

Add `false_invalidated_lines`, `collateral_downgraded_lines`, `directory_evictions`,
and peak occupancy (decision 3). An Invalidate or Downgrade event is collateral
when its line differs from the demand's target; only coherence-cause events
count. Write the config's mode and the new scope in result JSON, and update
`run_model.py`.

This stage changes **line RTL that Elliot owns**. The DPI adapter requires the
RTL to report every model counter (`static_assert` on `Counters`), so
`dgc_line_counters.sv` and `line_trace_tb.sv` must report the new counters
(region ones as 0) in the same stage, or `make rtl-test` fails. Follow the
counter row of the [change-together table](../README.md#change-these-together).
The final-review instruction authorizes these counter edits; it does not mark
the prior line RTL stage 4 reviewed. Decision 5 is accepted as `diagnostics_v2`.

Pass: old counters in the stage 0 files unchanged; `make model-test`;
`make rtl-test` 38/38; `make sv-lint`; `make sv-format-check`.

## Stage 4: test traces and end-to-end runs

- The 0004 directed tests as `workloads/tests/region-*-v1.trace`, with counts
  calculated by hand in [workloads/tests/README.md](../../workloads/tests/README.md).
  Recalculate the README's existing region columns: they were written under the
  old release rule.
- Replay the three line test traces in region mode: identical read data, new counts.
- Region configs under `configs/` (one with a small E to force replacement).
  Ask before staging them.
- Run the tiny presets in region mode with `make workload-run`.
- `make check`, `make model-test`, and the region runs from `make model-run`.

Then decide with Elliot: region RTL next, or the model-only fallback for region
and dual.
