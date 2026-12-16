# Dual-Granularity Directory Coherence

CSE 548 project by Elliot Norman and Joydeep Saha.

CPUs and accelerators increasingly share memory coherently, but tracking
coherence per cache line is expensive for programs with lots of private,
data-parallel data. Tracking coarser regions saves directory storage and lookups,
at the cost of false invalidations on small or irregular shared data. Many systems
give up and manage coherence in software instead.

This project asks whether one hardware directory that tracks both granularities
gets some of the benefit of each. It tracks a region as one coarse entry while one
agent uses it, and gives a line its own entry when another agent touches it. We compare line-only,
region-only, dual-grain, and software-managed coherence at equal tracking storage, on
synthetic workload patterns (the proposal's four, GEMM, CPU-to-accelerator data
passing, LLM decode, and bulk data with a few shared lines, and many more) and on a
few real-program traces. The measures are tracking storage, misses by cause (false
invalidations among them), directory lookups, and messages. Latency is a modeled
estimate from assumed coefficients, plus RTL cycles on small traces, and software's
flushes are counts and a modeled cost. Software mode is a best-case baseline and
exists in the model only; a negative result for the dual-grain directory is a
result.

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
evictions (the RTL runs all four).

A dirty cache line has writes that have not reached memory. A probe asks a cache
to give up write permission or invalidate its copy so another agent can access
the line safely. The scoreboard checks returned bytes against earlier writes;
SystemVerilog assertions (SVA) check message handling between completed operations.

## Status

- **Line mode works:** the model and the RTL agree after every record, with a
  data scoreboard and SVA, across the test traces and small generated workloads
  in `make rtl-test`.
- **Workload generators** cover the four proposal patterns and seventeen more:
  sparse gather, flag queue, read sharing, random, SpMV and BFS on a real
  matrix and graph, five sized so coherence rather than cache capacity
  drives the misses (partitioned reuse, paged LLM serving, agentic
  co-location, a task queue with work stealing, Zipf embedding lookups), a
  phase pattern for lazy merge and adversarial cases that each make one mode
  lose, a NIC ring, a copy engine, and two of Chai's collaboration patterns
  (histogram merge, in-place padding). Their traces are synthetic access patterns,
  not application executions. Traces of real programs under Valgrind Lackey
  (a GEMM, llama2.c decode, a hash index, a stencil) have a modeled accelerator
  side: a CPU loop standing in for the accelerator, or SCALE-Sim's traffic for the
  GEMMs ([`workloads/real/`](workloads/real/README.md)).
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
- **Model-only options** (each off by default): broadcast mode with no directory,
  untracked accelerators (uncached or self-invalidating), per-address-range coherence
  policy, mode switching per window, and variants of dual and region tracking such as
  hashed and skewed pools, a region victim by fewest lines, and region fill.
  The RTL also runs the owner bypass, lazy merge, the shared pool, sectored entries, the
  region buffer, probe filters A and C, the non-inclusive directory, and tables in SRAM
  ([`docs/configuration.md`](docs/configuration.md#rtl-subset) lists what it rejects).
- **Mode comparisons:** `make compare` runs line, region, dual, software and the options
  on the model at equal tracking bits. The committed results (synthetic workloads, model
  only) are `mode-compare` (324 runs), `workloads-v2` and `agents4-tiny` in
  [`results/`](results/); [`results/README.md`](results/README.md) covers the rest.
- **Sky130 synthesis:** `make asic-syn` synthesizes each directory design with Genus; its
  numbers are labeled "Sky130 synthesis; SRAM from CACTI (fakeram)".

## Where to start reading

1. [The protocol](docs/protocol.md): states, messages, and transitions.
2. [The trace walkthrough](workloads/tests/README.md): one small trace, step by
   step, with the expected result of each record.
3. [`model/src/coherence_model.cc`](model/src/coherence_model.cc): the protocol of all
   five modes, with no timing.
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
| `make hammer-flow` | Clone the course's Sky130 Hammer flow (ee477-hammer-cad, its tools and bsg_fakeram SRAM generator) at pinned commits into the git-ignored `third_party/`, and build fakeram's CACTI (needs network; Genus and Innovus run only on UW ECE hosts with the course licenses; `make clean` keeps it) |
| `make asic-syn` | Synthesize each `asic/dir_*` and `asic/cache_*` design (the directory per mode and option, and one cache with and without its bypass table) with Genus on Sky130, flip-flop tables, then write reg-to-reg, input-to-reg and power reports to `build/asic/<design>/syn-rundir/reports/`; one design with `ASIC_DESIGNS=dir_line`. Needs `make hammer-flow`, `make model-build` and a UW ECE host with the course licenses; 12-41 minutes per design |
| `make model-test` | Build and test the C++ model and generators (no VCS needed) |
| `make model-only-test` | Run `model-test` with the VCS and Verdi paths hidden, to confirm the model doesn't depend on them |
| `make model-run` | Replay the default trace and config; saves `result.json` under `runs/model/`. `MODEL_WARMUP_RECORDS=N` leaves the first N records out of the counters, `MODEL_TIMESERIES_EVERY=N` also saves `timeseries.csv` with one row per N records, and `MODEL_EVENT_LOG=1` saves `events.jsonl` (see [warm-up](docs/metrics.md#warm-up) and [time series and event log](docs/metrics.md#time-series-and-event-log)) |
| `make workload-fetch` | Download and verify the real input data (a matrix and a graph) for the `spmv` and `bfs` presets into `workloads/data/` |
| `make workload-test` | Test the generators and the real-trace converter (`WORKLOAD_SLOW=1` adds the small presets); `make model-test` also runs it |
| `make real-trace` | Compile a real program (`REAL_PROGRAM=gemm_pipeline`, `REAL_ARGS="32 4"`), trace it under Valgrind Lackey and write a `synthetic: false` trace and manifest into `REAL_TRACE_DIR`; `REAL_SCALESIM=1` takes the accelerator phases from SCALE-Sim instead (default directory `runs/real/gemm_pipeline-scalesim`); see [`workloads/real/`](workloads/real/README.md) |
| `make llama-trace LLAMA_DIR=... LLAMA_CONFIG=...` | Trace `LLAMA_STEPS` (default 8) tokens of LLM decode with llama2.c and the stories260K model, accelerator GEMMs from SCALE-Sim, into `runs/real/llama_decode-scalesim`; `LLAMA_DIR` holds the pinned downloads; see [LLM decode](workloads/real/README.md#llm-decode) |
| `make final-traces` | Trace the 12 `hash_index` and `stencil_tiles` runs of [final-workloads.yml](configs/experiments/final-workloads.yml) under Valgrind Lackey into `FINAL_TRACE_ROOT` (default `runs/real`); `make -j4 final-traces` builds four at a time (about 24 minutes at `-j3`); see [`workloads/real/`](workloads/real/README.md) |
| `make workload-run WORKLOAD_PRESET=gemm-tiny` | Generate a synthetic trace and replay it in the model; `WORKLOAD_FULL_CHECK_EVERY=N` runs the full check every N records (default 1) |
| `make compare` | Compare line, region, dual, software and broadcast modes and their options on the model at equal tracking bits (`COMPARE_EXPERIMENT=`, `COMPARE_JOBS=` 1 to 8; an experiment's real traces are read from `COMPARE_REAL_ROOT=`, default `runs/real`); writes `results/<experiment>/`, see [`configs/`](configs/README.md#experiments) |
| `make plots` | Plot a comparison's `summary.csv` into `results/<experiment>/plots/` (`PLOT_RESULTS=results/<experiment>`) |
| `make latency-estimate RESULTS="runs/model/<run>/result.json ..."` | Print a modeled latency estimate (additive, with a coefficient sweep) from saved results and `configs/experiments/latency-coefficients.yml`, with bypassed misses and the total with the region fill overlapped; never written into `result.json` |
| `make cacti-estimate RESULTS="runs/model/<run>/result.json ..."` | Print a CACTI estimate of directory-table area, energy per access and leakage at 22 nm (`CACTI_TECH_NM=`), and each model run's directory energy: dynamic from its table searches, leakage over its modeled trace time, reported apart; builds CACTI first |
| `make estimate-test` | Test the latency, software baseline, handoff lines and CACTI estimate scripts, `rtl_latency.py`'s table and `rtl_run.py` (no VCS) |
| `make viz VIZ_RESULT=runs/model/<run>` | Build the interactive run viewer (time series charts, directory entries, message diagram) from a model run made with `--timeseries-every` or `--event-log` into `VIZ_OUT` (default `runs/viz/`); see [`scripts/viz/`](scripts/viz/README.md) |
| `make viz-serve` | Serve `VIZ_OUT` with Python's `http.server` on 127.0.0.1 only, port `VIZ_PORT` (default 8765); from your own machine run `ssh -L 8765:127.0.0.1:8765 <lab host>` and open `http://127.0.0.1:8765/` |
| `make sim TEST=line_trace` | Run the line/region/dual RTL against the model on one trace |
| `make rtl-run SIM_TRACE=<trace> SIM_CONFIG=<config.yml> SEED=1` | Run one trace and config in the RTL (one `make sim` case, under its lock) and save `result.json` with its run details in `runs/rtl-run/<name>/` (`RTL_RUN_ROOT=` keeps the history outside `runs/`, `RTL_RUN_NAME=`, `RTL_RUN_REPLACE=1` to replace a run, `RTL_RUN_TRACE_MANIFEST=`); see [saved RTL results](docs/metrics.md#saved-rtl-results) |
| `make rtl-test` | Run the full RTL regression, up to 8 jobs at once (2 simulations, `RTL_TEST_CASE_JOBS=`); logs go to `runs/rtl-test/`. `RTL_TEST_TIER=core` or `smoke` runs a subset into `runs/rtl-test-subset/`. `RTL_TEST_TABLES=sram` runs every case whose configuration the SRAM-table build takes (decision 0003 section 11) into `runs/rtl-test-sram/`; see [`tb/sim/`](tb/sim/README.md) |
| `make rtl-latency` | Replay the twelve tiny presets of `configs/experiments/rtl-latency-tiny.yml` (every tiny preset the RTL regression replays on `default.yml`) through the RTL in every compared mode it runs (line, region, region_sectored, region_buffer, region_buffer_charged, dual, dual_merge, dual_pool, dual_pool_merge, dual_bypass, dual_bypass_charged, dual_bypass_resync, dual_bypass_resync_charged, dual_bypass_split, dual_bypass_split_charged, dual_bypass_resync_split, dual_bypass_resync_split_charged, line_hidden, dual_hidden) at `make compare`'s equal-storage capacities, in the regression's pool (memory-timing seeds 1-3: 2,736 cases), and tabulate `latency_cycles` per workload, mode and operation into `runs/rtl-latency/latency.md` (`RTL_LATENCY_OUT=`, `RTL_LATENCY_EXPERIMENT=`, `RTL_LATENCY_SEEDS=`; `RTL_LATENCY_TABLES=sram` runs the SRAM-table build's modes into `runs/rtl-latency-sram/`; `scripts/rtl_latency.py --dry-run` lists the cases without VCS) |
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
| `configs/` | Run configurations: `default.yml`, one folder per mode (`line/`, `region/`, `dual/`, `software/`, `broadcast/`) and per model-only option, `workloads/` for the generated presets, and `experiments/` for `make compare` |
| `scripts/` | Model runner, RTL regression, and doc checks |
| `mk/` | Tool paths; per-user overrides go in the ignored `mk/local.mk` |
| `asic/` | Sky130 synthesis designs and constraints for `make asic-syn` |
| `results/` | Curated results: the first three mode comparisons, and a report of the rest |
| `build/`, `runs/` | Disposable build products and run output |
