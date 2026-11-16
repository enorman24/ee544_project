# Mode Comparison Plan

Status: **approved by Elliot 2026-11-13 with all 11 recommendations**; Claude
orchestrates the stages with subagents. Implementation choices made while
orchestrating: the experiment files live in `configs/experiments/`; the script
is `scripts/compare_modes.py` (`make compare`); results go to
`results/mode-compare/`; the decision 7 variants are presets
`bulk_shared-small-interleave0` and `flag_queue-small-separate`, so the full
experiment is 9 workloads and 324 runs; "per 1,000 operations" means per 1,000
READ and WRITE records (`read_ops + write_ops`; the generators' read-modify-
write is a READ then a WRITE), without HANDOFFs.
Rules: [metrics](../metrics.md) (counters, storage formula, run details,
comparison discipline), [configuration](../configuration.md), and
[results](../../results/README.md). Log commands and outcomes in
[tasks](../tasks.md).

## Goal

Answer the proposal's question for line, region, and dual modes: how directory
storage, lookups, and false invalidations depend on the workload. Run each
workload in every mode on the model, keep the raw counters with their run
details, and write one summary table to `results/`. The software baseline
becomes a fourth column when its rules are accepted (11/23).

## What exists

- Eight generator patterns. Seven are for the comparison (`handoff`,
  `bulk_shared`, `gemm`, `llm_decode`, `sparse_gather`, `flag_queue`,
  `read_shared`); `random` is for testing only.
- The model's `diagnostics_v3` counters (metrics, Operations and Traffic
  sections). There are no message or byte counts and no table-search counts;
  those rules are still proposed.
- `tracking_bits` is specified but no script computes it.
- `read_grant: shared | exclusive` ([0006](../decisions/0006-exclusive-read-grant.md)).
- `model_runner --full-check-every N` (2026-11-13): per record it checks
  completion, read data, and the lines the record touched; the full memory and
  invariant check runs every N records and at the end. Comparison runs use
  N = 1000, recorded in each result's run details; `handoff-small` replays in
  0.06 s instead of 12.8 s.

## Decisions needed

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | Backend | Model only, labeled `backend: model`. `make rtl-test` already shows the RTL matches the model on the tiny presets in every mode. Optionally spot-check one small run per mode on the RTL |
| 2 | Storage budgets | Two budgets, both from line mode: line mode with L equal to all cached lines (`2 * cache_lines_per_agent`, enough to track every cached line) and with half that (directory pressure). Region mode gets the largest E within each budget. Report the achieved bits for every run |
| 3 | Splitting a dual budget between its two tables | Half the bits to each table (largest L, then largest E, within half the budget each). Other splits belong to the 11/30 sweeps. Example with `workloads-small.yml` geometry (64 cache lines per agent, R = 4): line L = 128 is 3,975 bits; region E = 136 is 3,952; dual L = 63, E = 66 is 3,946 |
| 4 | Equal-entry runs too | No. The current configs (L = 128, E = 32) stay as test configs; metrics requires their bit budgets to be shown if used, and equal bits is the fair version of the question |
| 5 | Grant | Every mode with `read_grant: exclusive` as the headline (0006, row 6), and `shared` as a second column |
| 6 | Workload sizes and seeds | The `-small` presets, seeds 1–3, reporting median and range. 7 workloads × 3 modes × 2 grants × 2 budgets × 3 seeds = 252 runs |
| 7 | Granularity knobs | Two extra workload variants, as presets: `bulk_shared` with `interleave_lines` 0 (no region shares agents) beside the small preset's value, and `flag_queue` with `separate_control: 1`. Full knob sweeps wait for 11/30 |
| 8 | Trace statistics (lines touched per region, regions used by both agents, lines used by both agents) | Computed by the generator while it builds the trace and saved in `manifest.json`. A Python trace reader would break the one-parser rule (AGENTS.md) |
| 9 | Where the experiment is defined | One full-YAML experiment file read only by the Python runner (configuration.md allows this for sweeps), expanded into flat configs under `runs/`. No new files in `configs/` |
| 10 | What goes in `results/` | Raw counters per run (CSV, with trace hash, seed, configuration, and run details) and a summary table per workload and mode (CSV and a short Markdown table), plus the exact command. Bulk runs stay in ignored `runs/` |
| 11 | Derived numbers | `tracking_bits`; peak entries over capacity; per 1,000 operations: directory demand lookups, invalidated lines by cause, false invalidations, collateral downgrades, downgrades, dirty writebacks by cause, memory line reads and writes, permission misses, directory evictions, and split counters. Ratios to line mode with the same grant and budget. Raw counters stay separate |

## Stage 1: trace statistics and storage calculation

- Generator: per trace, lines touched, regions touched, mean and maximum lines
  touched per region (per agent and total), regions touched by both agents,
  and lines touched by both agents, written to `manifest.json`. Tests with
  hand-counted values on a small builder trace.
- A Python function for `tracking_bits` from a configuration, tested against
  the metrics example (500, 118, 622) and the stage 2 budget rule.

Pass: `make workload-test`, `make model-test`, `make check`.

## Stage 2: experiment definition and runner

- The experiment file (decisions 2, 3, 5, 6, 7) and a runner script under
  `scripts/` that expands it, generates each trace once per seed, runs every
  configuration through `run_model.py`, and runs independent model runs in
  parallel with isolated run directories. Failed runs keep `failure.json` and
  stay out of the table.
- A Make target (`make compare`), added to `make help` and the README.

Pass: a reduced experiment (tiny presets, one seed) runs end to end; tests for
expansion and budget selection.

## Stage 3: summary and first results

- Aggregation into the CSVs and Markdown table of decision 10, with the
  derived numbers of decision 11.
- The full experiment, then a short findings note in `results/README.md`:
  what each workload shows and why, tied to its trace statistics, and labeled
  synthetic and model-only.

Pass: full run completes; `make check`; an independent review of the numbers
against two hand-checked runs.
