# Repository and experiment tools

Run `make check` (which uses `.venv`) to validate relative
Markdown file links. The checker resolves the repository from its own path,
ignores generated output directories, and uses only the Python standard library.

Model tools (standard library only; Make supplies the paths):

- `model_build_info.py`: records source file hashes, compiler, and flags. After
  linking, it checks that the inputs stayed unchanged and records the binary hash.
- `run_model.py`: runs the model and saves its inputs, results, and build details
  (`make model-run`). The C++ model parses the configuration and trace; the script
  gets the seed from the model's result. It copies the binary into each run's
  directory; `--shared-binary` runs and hashes it in place instead (the caller
  keeps it unchanged).
- `test_model_runner.py`: subprocess integration tests for both.

- `compare_modes.py`: the mode comparison (`make compare`). It expands an
  experiment file from `configs/experiments/` into flat run configurations,
  generates each trace once, replays every configuration through `run_model.py` in
  parallel (`--jobs` 1 to 8, pinned to the regression's 8 CPUs) against one copy of
  the model binary per experiment (in its work directory), and writes
  `results/<experiment>/`. It also holds `tracking_bits` and
  the equal-budget selection by whole sets.
- `test_compare_modes.py`: tests for storage bits, budget selection, expansion, and
  aggregation on a fake result set (no model run).
- `plot_results.py`: figures from a comparison's `summary.csv` (`make plots
  PLOT_RESULTS=results/<experiment>`): misses vs. budget, smallest sufficient budget,
  miss causes, bypass-eligible share, and tracking bits, as PNG in `plots/` (`--svg`
  adds SVG). Needs matplotlib. `test_plot_results.py` tests it on a fake summary.
- `latency_estimate.py`: a modeled latency estimate from saved results'
  `diagnostics_v4` counters and a coefficient file
  (`configs/experiments/latency-coefficients.yml`), with a coefficient sweep
  (`make latency-estimate`). Additive; printed, never saved into `result.json`.
- `cacti_estimate.py`: area, read and write energy, leakage, and dynamic energy of
  each directory table from CACTI 7 (`make cacti-estimate`). A software-mode
  result has no directory tables, so its section reports only `tracking_bits` 0.
- `test_latency_estimate.py`, `test_cacti_estimate.py`: hand-built results; CACTI
  tests use a stand-in program, plus one real-CACTI test that skips when CACTI is
  not built (`make estimate-test`).

RTL tools:

- `rtl_test.py`: the RTL regression (`make rtl-test`). It generates the tiny
  presets, builds every simv the cases need, runs the cases in a pool of at
  most 8 jobs and 2 simulations (pinned to 8 CPUs, fewer jobs on a busy
  machine), and reports PASS or FAIL per case. Logs, `summary.json`, `run.log`
  and repro traces go to `runs/rtl-test/`, or for a tier or filter to
  `runs/rtl-test-subset/`. See [tb/sim/](../tb/sim/README.md).
- `rtl_latency.py`: `make rtl-latency`, an experiment's presets on the line, region
  and dual RTL at `compare_modes.py`'s equal-storage capacities, run in
  `rtl_test.py`'s pool under its locks, with `latency_cycles` tabulated per workload,
  mode and operation; `test_rtl_latency.py` tests its table (`make estimate-test`).
- `quick_check.py`: `make quick`, the checks that the changed files call for,
  pinned to 8 CPUs like the regression.
- `test_rtl_test.py`: tests for both without VCS: the pool's governor on fake
  readings, the pool on trivial commands (license back-off, signals, parent
  death), locks, tiers, output directories and the simv command
  (`make model-test`).
