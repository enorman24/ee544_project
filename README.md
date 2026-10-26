# Dual-Granularity Directory Coherence


## Current status

The repository scaffold is in place, and a draft specification covers protocol
behavior, trace/configuration formats, counters, and a hand-checkable
producer/consumer fixture (`workloads/fixtures/producer-consumer-v1.trace` with
`configs/oct19-handoff.yml`). The selected starting point is MSI, two agents,
globally serialized operations, and splitting on another agent's access.
Line-mode rules are accepted; region, dual-grain, and software rules remain
under review.

The VCS/Verdi Make flow runs a smoke test only. The reference model, trace
parser, RTL, and workload generators are not implemented. Fixture expectations
are hand-derived, not simulation results.

## Getting started

From the repository root, with GNU Make and Python 3:

```sh
make help
make venv
make check
make env
make sim
```

- `make venv` creates `.venv/` and installs `requirements.txt`. All repository
  Python runs from it; Python targets create it automatically when missing.
  `BASE_PYTHON=python3.12 make venv` selects the interpreter used to create it.
- `make check` checks relative file links in Markdown documentation. It does
  not run model or RTL verification.
- `make env` prints the resolved VCS/Verdi paths and license server.
- `make sim` compiles and runs `TEST` (default `smoke`, a simulator flow check)
  with VCS; `make view` opens its waveform in Verdi. See
  [tb/sim/](tb/sim/README.md) for variables, tool versions, and overrides.
- `make dirs` creates ignored `build/` and `runs/`; `make clean` removes them
  (it keeps `.venv/`).

The simulator targets default to the UW ECE lab VCS Q-2020.03-SP1 and Verdi
installations and need the UW Synopsys license server. The C++ model will be
C++17 built with GNU Make (system g++ 8.5); it does not exist yet.

## Layout

| Path | Purpose |
| --- | --- |
| `docs/` | Protocol, trace format, metrics, and design decisions |
| `rtl/` | Directory RTL, shared types, and private caches |
| `tb/` | Agents, scoreboard, assertions, directed/random tests |
| [`tb/sim/`](tb/sim/README.md) | VCS/Verdi Make flow and the smoke flow check |
| `mk/` | Tool paths (`env.mk`) and optional ignored `local.mk` overrides |
| `model/` | Standalone C++ reference model and tests |
| `workloads/` | Trace generators and small reference fixtures |
| `configs/` | Reproducible mode and geometry configurations |
| `scripts/` | Repository checks and future experiment tools |
| `results/` | Curated measurements and reproduction records |
| `report/` | Report source, selected figures, and demo notes |
| `build/`, `runs/` | Disposable build products and generated run artifacts |

