# Dual-Granularity Directory Coherence

CSE 548 project by Elliot Norman and Joydeep Saha.

CPUs and accelerators increasingly share memory coherently, but tracking
coherence per cache line is expensive for programs with lots of private,
data-parallel data. Tracking coarser regions saves directory storage and lookups,
at the cost of false invalidations on small or irregular shared data. Many systems
give up and manage coherence in software instead.

This project asks whether one hardware directory that tracks both granularities
gets some of the benefit of each. It tracks a region as one coarse entry while one
agent uses it, and gives a line its own entry when another agent touches it. We compare four
configurations (line-only, region-only, dual-grain, and software-managed) on four
synthetic workload patterns (GEMM, CPU-to-accelerator data passing, LLM decode, and
bulk data with a few shared lines), measuring storage, false invalidations, latency,
and flushes.

## How it fits together

```text
generators or hand-written test traces  -->  trace + config
                                              |
              +-------------------------------+
              |                               |
     C++ model (model/)                RTL in VCS (rtl/, tb/)
     replays the trace;                replays the same trace; after every
     result.json has the counters      record the testbench sends its state
                                       through DPI-C to the same C++ model,
                                       which must match exactly
```

A trace is a globally serial list of READ, WRITE, and HANDOFF records, so one
operation runs at a time. Every execution is therefore trivially sequentially
consistent, and the project measures coherence costs, not consistency behavior. The
protocol is MSI with 2 to 16 agents in the model and the RTL, and writes dirty
data back through memory by default; options add an exclusive read grant,
direct cache-to-cache forwarding, Upgrades without data and silent clean
evictions (the RTL runs all but silent evictions).

A dirty cache line has writes that have not reached memory. A probe asks a cache
to give up write permission or invalidate its copy so another agent can access
the line safely. The scoreboard checks returned bytes against earlier writes;
SystemVerilog assertions (SVA) check message handling between completed operations.

## Status

- **Line mode works:** the model and the RTL agree after every record, with a
  data scoreboard and SVA, across the test traces and small generated workloads
  in `make rtl-test`.
- **Workload generators** cover the four proposal patterns and eleven more:
  sparse gather, flag queue, read sharing, random, SpMV and BFS on a real
  matrix and graph, and five sized so coherence rather than cache capacity
  drives the misses (partitioned reuse, paged LLM serving, agentic
  co-location, a task queue with work stealing, Zipf embedding lookups). Their traces are synthetic access patterns, not application
  executions.
- **Region mode works in the model and the RTL:** directed traces match
  hand-calculated counters, with a byte scoreboard, and the RTL agrees with the
  model in `make rtl-test`.
- **Dual mode works in the model and the RTL:** directed traces match
  hand-calculated counters, with a byte scoreboard and the dual invariants, and
  the RTL agrees with the model in `make rtl-test`.
- **Software mode works in the model only:** valid/dirty caches with explicit
  HANDOFF flushes and invalidations; directed traces match hand-calculated
  counters, and a trace missing a handoff fails with a stale read.
- **Caches and directory tables can be set-associative**, with round-robin or
  tree pseudo-LRU replacement, and results count traffic by message type and
  link, in the model and the RTL.
- **First mode comparison:** `make compare` runs line, region, and dual mode on
  the model at equal tracking bits; the results (324 runs, synthetic workloads,
  model only) are in [`results/mode-compare/`](results/mode-compare/).

## Where to start reading

1. [The protocol](docs/protocol.md): states, messages, and transitions.
2. [The trace walkthrough](workloads/tests/README.md): one small trace, step by
   step, with the expected result of each record.
3. [`model/src/coherence_model.cc`](model/src/coherence_model.cc): the protocol of all
   four modes, with no timing.
4. [`rtl/directory/dgc_line_dir.sv`](rtl/directory/dgc_line_dir.sv) and
   [`rtl/cache/dgc_line_cache.sv`](rtl/cache/dgc_line_cache.sv): the same protocol as
   hardware, with real channels and backpressure.
5. [`tb/dpi/dgc_dpi.hpp`](tb/dpi/dgc_dpi.hpp): what is compared between RTL and model.

[`docs/`](docs/README.md) holds the specifications, including
[trace format](docs/trace-format.md), [configuration](docs/configuration.md), and
[metrics](docs/metrics.md), and a map of
[what must change together](docs/README.md#change-these-together).
[`docs/tasks.md`](docs/tasks.md) has the current state and open decisions, and
[`AGENTS.md`](AGENTS.md) has the development rules for agents and humans.

## Running it

From the repository root, with GNU Make and Python 3. `make help` lists every target.

A first run on a UW ECE lab machine:

```sh
git clone git@github.com:enorman24/ee544_project.git && cd ee544_project
make setup                          # .venv, CACTI, and the SpMV/BFS input data (needs network)
make model-test                     # the model and generators; no license needed
RTL_TEST_TIER=smoke make rtl-test   # 6 RTL cases against the model; needs VCS and the license
```

| Command | What it does |
| --- | --- |
| `make setup` | Set up a fresh checkout: runs `make venv`, `make cacti`, and `make workload-fetch` (needs network) |
| `make venv` | Create `.venv/`; all repository Python runs from it |
| `make cacti` | Clone CACTI 7 at a pinned commit and build it under `build/tools/cacti/` (needs network; `make clean` removes it) |
| `make model-test` | Build and test the C++ model and generators (no VCS needed) |
| `make model-only-test` | Run `model-test` with the VCS and Verdi paths hidden, to confirm the model doesn't depend on them |
| `make model-run` | Replay the default trace and config; saves `result.json` under `runs/model/` |
| `make workload-fetch` | Download and verify the real input data (a matrix and a graph) for the `spmv` and `bfs` presets into `workloads/data/` |
| `make workload-test` | Test the generators and the real-trace converter (`WORKLOAD_SLOW=1` adds the small presets); `make model-test` also runs it |
| `make real-trace` | Compile a real program (`REAL_PROGRAM=gemm_pipeline`, `REAL_ARGS="32 4"`), trace it under Valgrind Lackey and write a `synthetic: false` trace and manifest into `REAL_TRACE_DIR`; `REAL_SCALESIM=1` takes the accelerator phases from SCALE-Sim instead (default directory `runs/real/gemm_pipeline-scalesim`); see [`workloads/real/`](workloads/real/README.md) |
| `make llama-trace LLAMA_DIR=... LLAMA_CONFIG=...` | Trace `LLAMA_STEPS` (default 8) tokens of LLM decode with llama2.c and the stories260K model, accelerator GEMMs from SCALE-Sim, into `runs/real/llama_decode-scalesim`; `LLAMA_DIR` holds the pinned downloads; see [LLM decode](workloads/real/README.md#llm-decode) |
| `make workload-run WORKLOAD_PRESET=gemm-tiny` | Generate a synthetic trace and replay it in the model; `WORKLOAD_FULL_CHECK_EVERY=N` runs the full check every N records (default 1) |
| `make compare` | Compare line, region, and dual modes on the model at equal tracking bits (`COMPARE_EXPERIMENT=`, `COMPARE_JOBS=` 1 to 8); writes `results/<experiment>/`, see [`configs/`](configs/README.md#experiments) |
| `make plots` | Plot a comparison's `summary.csv` into `results/<experiment>/plots/` (`PLOT_RESULTS=results/<experiment>`) |
| `make latency-estimate RESULTS="runs/model/<run>/result.json ..."` | Print a modeled latency estimate (additive, with a coefficient sweep) from saved results and `configs/experiments/latency-coefficients.yml`; never written into `result.json` |
| `make cacti-estimate RESULTS="runs/model/<run>/result.json ..."` | Print a CACTI estimate of directory-table area, energy per access, and leakage at 22 nm (`CACTI_TECH_NM=`); builds CACTI first |
| `make estimate-test` | Test the latency and CACTI estimate scripts and `rtl_latency.py`'s table |
| `make sim TEST=line_trace` | Run the line/region/dual RTL against the model on one trace |
| `make rtl-test` | Run the full RTL regression, up to 8 jobs at once (2 simulations, `RTL_TEST_CASE_JOBS=`); logs go to `runs/rtl-test/`. `RTL_TEST_TIER=core` or `smoke` runs a subset into `runs/rtl-test-subset/`; see [`tb/sim/`](tb/sim/README.md) |
| `make rtl-latency` | Replay the tiny presets of `configs/experiments/mode-compare-tiny.yml` through the line, region and dual RTL at `make compare`'s equal-storage capacities, in the regression's pool (memory-timing seeds 1-3), and tabulate `latency_cycles` per workload, mode and operation into `runs/rtl-latency/latency.md` (`RTL_LATENCY_OUT=`, `RTL_LATENCY_EXPERIMENT=`, `RTL_LATENCY_SEEDS=`) |
| `make quick` | Run the checks the changed files call for (docs, lint, model tests, the core RTL tier); not a substitute for `make rtl-test` |
| `make view TEST=line_trace` | Open the waveform in Verdi |
| `make sv-lint`, `make sv-format-check` | Check SystemVerilog style with Verible |
| `make check` | Check Markdown links |

The simulator targets default to the UW ECE lab VCS Q-2020.03-SP1 and Verdi and need
the UW Synopsys license server; see [`tb/sim/`](tb/sim/README.md). The paths in
`mk/env.mk` point at a course install; if you can't read it, set `VCS_HOME` and
`VERDI_HOME` in `mk/local.mk`. The model builds
with the system g++ and needs no license; see [`model/`](model/README.md). For
generator options, see [`workloads/generators/`](workloads/generators/README.md).
Verible isn't on the lab machines: install a
[release](https://github.com/chipsalliance/verible/releases) on your `PATH`, or set
`VERIBLE_FORMAT` and `VERIBLE_LINT`.

## Layout

| Path | Purpose |
| --- | --- |
| `docs/` | Protocol, trace format, configuration, metrics, and design decisions |
| `rtl/` | Directory, private caches, shared types, and counters |
| `tb/` | Testbench memory, assertions, the DPI adapter, and test tops in `sim/` |
| `model/` | C++ reference model and its tests |
| `workloads/` | Trace generators, real-program traces, and hand-written test traces |
| `configs/` | Run configurations: `default.yml`, one folder per mode (`line/`, `region/`, `dual/`, `software/`), `workloads/` for the generated presets, and `experiments/` for `make compare` |
| `scripts/` | Model runner, RTL regression, and doc checks |
| `mk/` | Tool paths; per-user overrides go in the ignored `mk/local.mk` |
| `results/` | Curated results: the mode comparison |
| `build/`, `runs/` | Disposable build products and run output |
