# Standalone reference model

The C++ model runs a trace one operation at a time and checks that reads return
the bytes written earlier. It also counts cache hits, misses, memory transfers,
and other coherence events, then writes a JSON result. All four modes are
implemented; software mode runs in the model only. The same model checks the line,
region, and dual RTL and runs standalone experiments.

Run from the repository root:

- `make model-build` builds the test binaries and `build/model/model_runner`.
- `make model-test` runs the parser, core, replay, allocation-failure,
  config-to-SystemVerilog, and DPI adapter suites, then the Python tests of
  saved run details, `compare_modes`, the latency and CACTI scripts, and the
  workload generators (`make help` lists each).
- `make model-only-test` runs `model-test` with the VCS and Verdi paths hidden,
  in `build/model-only`, to confirm the model doesn't depend on them.
- `make model-run` replays the producer/consumer test trace (or
  `MODEL_CONFIG=... MODEL_TRACE=...`) and prints the saved result path.

C++17 with g++ 8.5 is sufficient; no simulator headers or license are needed.
The scripts that record build and run details use the `.venv` Python standard library only.
Override `MODEL_BUILD_DIR` and `MODEL_RUN_ROOT` (default `runs/model`) together
with any target; they apply consistently.

## Running and results

`model_runner --config PATH --trace PATH` parses both complete inputs, replays
them, and only then prints one success JSON object to stdout. It exits 2 for
usage errors and 1 for input, scoreboard, or internal failures, with the file
name and line/seq context on stderr. Use `make model-run` to save inputs and
build details with the result.

`--full-check-every N` (default 1) is for comparison runs over large traces. The
scoreboard always checks completion metadata, read bytes, READ literals, and the
lines a record touched (its own bytes and every line its events name). Every N
records and on the last one it also validates all invariants and compares all
of memory; between those, the model skips its own invariant check too, since the
full check validates the same state. At 1 every record gets the full check.
`make model-test` and `make rtl-test` always use 1. `run_model.py` and
`make workload-run WORKLOAD_FULL_CHECK_EVERY=N` pass the value through and save
it as `provenance.full_check_every`.

`scripts/run_model.py` copies the config, trace, executable, and build details
into a new directory for each run. It checks the executable's hash against the
build record and runs the saved copy. A successful run produces `result.json`,
with run details in its `provenance` field. A failed run produces `failure.json`
and keeps its logs and inputs so you can reproduce the failure. It exits nonzero
and leaves no `result.json`.
The format is in [metrics](../docs/metrics.md#model-result-format-v1).

`build/model/build-inputs.json` records hashes of the sources, headers, tests,
Make files, runner scripts, and the five specifications listed in `model.mk`,
plus the compiler and flags. Make rebuilds the model when this record changes,
including when a listed specification changes. After linking,
`model_runner.build.json` records the checked inputs, executable hash, and Git
commit. File hashes also identify uncommitted and untracked inputs.

- [include/](include/README.md): public model interfaces.
- `src/`: protocol implementation and standalone trace replay.
- [tests/](tests/README.md): directed correctness and reference comparisons.
- `tools/`: `dgc_cfg_sv`, which writes the RTL configuration package from a
  config using the model's parser. It is kept out of `src/` so the library
  linked into VCS has no second `main`.

Keep the protocol core independent of trace serialization, statistics output,
and VCS adapters. Bring up line-only behavior before other modes. A standalone
build must work without a simulator installation or license.
