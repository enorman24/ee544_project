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
protocol is MSI with two agents and writes dirty data back through memory.

A dirty cache line has writes that have not reached memory. A probe asks a cache
to give up write permission or invalidate its copy so another agent can access
the line safely. The scoreboard checks returned bytes against earlier writes;
SystemVerilog assertions (SVA) check message handling between completed operations.

## Status

- **Line mode works:** the model and the RTL agree after every record, with a
  data scoreboard and SVA, across the test traces and small generated workloads
  in `make rtl-test`.
- **Workload generators** cover all four patterns. Their traces are synthetic access
  patterns, not application executions.
- **Region mode works in the model and the RTL:** directed traces match
  hand-calculated counters, with a byte scoreboard, and the RTL agrees with the
  model in `make rtl-test`.
- **Dual mode works in the model and the RTL:** directed traces match
  hand-calculated counters, with a byte scoreboard and the dual invariants, and
  the RTL agrees with the model in `make rtl-test`.
- **Software mode remains proposed and unimplemented.** There are no
  cross-mode evaluation results yet.

## Where to start reading

1. [The protocol](docs/protocol.md): states, messages, and transitions.
2. [The trace walkthrough](workloads/tests/README.md): one small trace, step by
   step, with the expected result of each record.
3. [`model/src/coherence_model.cc`](model/src/coherence_model.cc): the shared line
   and region protocol, with no timing.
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

| Command | What it does |
| --- | --- |
| `make setup` | Set up a fresh checkout: runs `make venv`, `make cacti`, and `make workload-fetch` (needs network) |
| `make venv` | Create `.venv/`; all repository Python runs from it |
| `make cacti` | Clone CACTI 7 at a pinned commit and build it under `build/tools/cacti/` (needs network; `make clean` removes it) |
| `make model-test` | Build and test the C++ model and generators (no VCS needed) |
| `make model-only-test` | Run `model-test` with the VCS and Verdi paths hidden, to confirm the model doesn't depend on them |
| `make model-run` | Replay the default trace and config; saves `result.json` under `runs/model/` |
| `make workload-fetch` | Download and verify the real input data (a matrix and a graph) for the `spmv` and `bfs` presets into `workloads/data/` |
| `make workload-run WORKLOAD_PRESET=gemm-tiny` | Generate a synthetic trace and replay it in the model; `WORKLOAD_FULL_CHECK_EVERY=N` runs the full check every N records (default 1) |
| `make compare` | Compare line, region, and dual modes on the model at equal tracking bits (`COMPARE_EXPERIMENT=`, `COMPARE_JOBS=`); writes `results/<experiment>/`, see [`configs/`](configs/README.md#experiments) |
| `make sim TEST=line_trace` | Run the line/region/dual RTL against the model on one trace |
| `make rtl-test` | Run the full RTL regression; logs go to `runs/rtl-test/` |
| `make view TEST=line_trace` | Open the waveform in Verdi |
| `make sv-lint`, `make sv-format-check` | Check SystemVerilog style with Verible |
| `make check` | Check Markdown links |

The simulator targets default to the UW ECE lab VCS Q-2020.03-SP1 and Verdi and need
the UW Synopsys license server; see [`tb/sim/`](tb/sim/README.md). The model builds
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
| `workloads/` | Trace generators and hand-written test traces |
| `configs/` | Mode and geometry configurations |
| `scripts/` | Model runner, RTL regression, and doc checks |
| `mk/` | Tool paths; per-user overrides go in the ignored `mk/local.mk` |
| `results/` | Curated results (empty so far) |
| `build/`, `runs/` | Disposable build products and run output |
