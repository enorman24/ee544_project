SHELL := /bin/sh
.DEFAULT_GOAL := help
ROOT := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

# All repository Python runs from .venv (created from requirements.txt).
BASE_PYTHON ?= python3
VENV := .venv
PYTHON := PYTHONPATH= $(VENV)/bin/python

include mk/env.mk
# model.mk comes before vcs.mk: simulator prerequisites use MODEL_SOURCES.
include model/model.mk
include tb/sim/vcs.mk
include workloads/workloads.mk
include mk/verible.mk
include mk/cacti.mk
include mk/hammer.mk

.PHONY: help setup venv check dirs clean compare plots estimate-test latency-estimate cacti-estimate quick viz viz-serve

# One-time setup of a fresh checkout: the Python environment, CACTI, and the
# real input data for the spmv and bfs presets.
setup: venv cacti workload-fetch

# Mode comparison on the model (plan: docs/plans/2026-11-13-mode-comparison.md).
# Results go to $(COMPARE_RESULTS_ROOT)/<experiment name>/.
COMPARE_EXPERIMENT ?= configs/experiments/mode-compare.yml
COMPARE_JOBS ?= 4
COMPARE_WORK_ROOT ?= runs/compare
COMPARE_RESULTS_ROOT ?= results
# An experiment's real_traces are directories here, made by make real-trace or make llama-trace.
COMPARE_REAL_ROOT ?= runs/real

compare: export DGC_COMPARE_EXPERIMENT = $(COMPARE_EXPERIMENT)
compare: export DGC_COMPARE_WORK_ROOT = $(COMPARE_WORK_ROOT)
compare: export DGC_COMPARE_RESULTS_ROOT = $(COMPARE_RESULTS_ROOT)
compare: export DGC_COMPARE_REAL_ROOT = $(COMPARE_REAL_ROOT)
compare: export DGC_MODEL_RUNNER = $(MODEL_RUNNER)
compare: export DGC_MODEL_BUILD_INFO = $(MODEL_RUNNER_INFO)
compare: $(MODEL_RUNNER_INFO) | $(VENV)/.installed
	$(PYTHON) scripts/compare_modes.py --experiment "$$DGC_COMPARE_EXPERIMENT" \
	  --binary "$$DGC_MODEL_RUNNER" --build-info "$$DGC_MODEL_BUILD_INFO" --jobs $(COMPARE_JOBS) \
	  --work-root "$$DGC_COMPARE_WORK_ROOT" --results-root "$$DGC_COMPARE_RESULTS_ROOT" \
	  --real-trace-root "$$DGC_COMPARE_REAL_ROOT"

# Figures from a comparison's summary.csv (scripts/plot_results.py), written to
# $(PLOT_RESULTS)/plots/.
PLOT_RESULTS ?=

plots: | $(VENV)/.installed
	test -n "$(PLOT_RESULTS)" || { echo 'set PLOT_RESULTS=results/<experiment>'; exit 1; }
	$(PYTHON) scripts/plot_results.py $(PLOT_RESULTS)

# Estimates from saved model results (docs/metrics.md): RESULTS is one or more
# result.json files, e.g. RESULTS="runs/model/<run>/result.json".
LATENCY_COEFFICIENTS ?= configs/experiments/latency-coefficients.yml
CACTI_TECH_NM ?= 22

latency-estimate: | $(VENV)/.installed
	test -n "$(RESULTS)" || { echo 'set RESULTS="path/result.json ..."'; exit 1; }
	$(PYTHON) scripts/latency_estimate.py --coefficients $(LATENCY_COEFFICIENTS) $(RESULTS)

cacti-estimate: $(CACTI) | $(VENV)/.installed
	test -n "$(RESULTS)" || { echo 'set RESULTS="path/result.json ..."'; exit 1; }
	$(PYTHON) scripts/cacti_estimate.py --cacti-dir $(CACTI_DIR) --tech-nm $(CACTI_TECH_NM) \
	  --coefficients $(LATENCY_COEFFICIENTS) $(RESULTS)

estimate-test: | $(VENV)/.installed
	$(PYTHON) scripts/test_latency_estimate.py
	$(PYTHON) scripts/test_software_baseline.py
	$(PYTHON) scripts/test_handoff_lines.py
	$(PYTHON) scripts/test_cacti_estimate.py
	$(PYTHON) scripts/test_rtl_latency.py
	$(PYTHON) scripts/test_rtl_run.py

# Run viewer (scripts/viz/): VIZ_RESULT is a model run directory; the page and its
# data go to VIZ_OUT, which viz-serve serves on 127.0.0.1 only.
VIZ_RESULT ?=
VIZ_OUT ?= runs/viz
VIZ_PORT ?= 8765

viz: | $(VENV)/.installed
	test -n "$(VIZ_RESULT)" || { echo 'set VIZ_RESULT=runs/model/<run>'; exit 1; }
	$(PYTHON) scripts/viz/build_viz.py $(VIZ_RESULT) --out $(VIZ_OUT)

viz-serve: | $(VENV)/.installed
	test -f $(VIZ_OUT)/data.json || { echo 'run make viz VIZ_RESULT=<run dir> first'; exit 1; }
	@echo 'Serving $(VIZ_OUT) at http://127.0.0.1:$(VIZ_PORT)/; Ctrl-C stops it.'
	$(PYTHON) -m http.server $(VIZ_PORT) --bind 127.0.0.1 --directory $(VIZ_OUT)

help:
	@printf '%s\n' 'Available commands:'
	@printf '  %-24s  %s\n' \
	  'make setup'             'Set up a fresh checkout: venv, cacti, workload-fetch' \
	  'make venv'              'Create .venv and install dependencies' \
	  'make cacti'             'Clone and build CACTI 7 under build/tools/' \
	  'make hammer-flow'       'Clone the ee477 Sky130 Hammer flow into third_party/' \
	  'make asic-syn'          'Synthesize the asic/ designs (Genus, Sky130, flip-flop tables)' \
	  'make check'             'Check Markdown links' \
	  'make model-build'       'Build model tests and runner' \
	  'make model-test'        'Run all model and workload tests' \
	  'make model-only-test'   'Run model-test with VCS and Verdi paths hidden' \
	  'make model-core-test'   'Test line coherence logic' \
	  'make model-replay-test' 'Test data scoreboard, replay and JSON' \
	  'make model-cfg-sv-test' 'Test config-to-SystemVerilog conversion' \
	  'make model-dpi-test'    'Test DPI adapter (no VCS)' \
	  'make model-runner-test' 'Test runner and saved run details' \
	  'make model-run'         'Replay MODEL_TRACE with MODEL_CONFIG (MODEL_WARMUP_RECORDS=, MODEL_TIMESERIES_EVERY=, MODEL_EVENT_LOG=1)' \
	  'make workload-fetch'    'Download input data for the spmv and bfs presets' \
	  'make workload-gen'      'Generate WORKLOAD_PRESET with WORKLOAD_CONFIG/SEED' \
	  'make workload-run'      'Generate and replay a workload (WORKLOAD_FULL_CHECK_EVERY=N)' \
	  'make workload-test'     'Test generators and real traces (WORKLOAD_SLOW=1 adds small presets)' \
	  'make real-trace'        'Trace REAL_PROGRAM under Valgrind into REAL_TRACE_DIR (REAL_ARGS=, REAL_SCALESIM=1)' \
	  'make llama-trace'       'Trace llama2.c LLM decode into LLAMA_TRACE_DIR (LLAMA_DIR=, LLAMA_CONFIG=, LLAMA_STEPS=)' \
	  'make final-traces'      'Trace the 12 final-workloads programs into FINAL_TRACE_ROOT (default runs/real; use make -j4)' \
	  'make compare'           'Compare modes on the model (COMPARE_EXPERIMENT=, COMPARE_JOBS=, COMPARE_REAL_ROOT=)' \
	  'make plots'             'Plot a comparison (PLOT_RESULTS=results/<experiment>)' \
	  'make latency-estimate'  'Modeled latency from RESULTS="result.json ..." (LATENCY_COEFFICIENTS=)' \
	  'make cacti-estimate'    'CACTI area and energy from RESULTS="result.json ..." (CACTI_TECH_NM=)' \
	  'make estimate-test'     'Test the latency, software baseline, handoff lines and CACTI estimate scripts, rtl_latency.py and rtl_run.py' \
	  'make viz'               'Build the run viewer for VIZ_RESULT=<run dir> into VIZ_OUT (runs/viz)' \
	  'make viz-serve'         'Serve VIZ_OUT on 127.0.0.1:VIZ_PORT (8765) for an ssh port forward' \
	  'make dirs'              'Create build/ and runs/' \
	  'make env'               'Show tool paths and license server' \
	  'make sim-build'         'Compile TEST with VCS' \
	  'make sim'               'Build and run TEST; check PASS' \
	  'make line-rtl-test'     'Run all line-mode RTL test traces' \
	  'make rtl-test'          'Run the RTL regression (RTL_TEST_TIER=, _JOBS=, _CASE_JOBS=, _FILTER=, _TABLES=sram)' \
	  'make rtl-latency'       'RTL latency per mode on tiny presets (RTL_LATENCY_OUT=, _EXPERIMENT=, _SEEDS=, _TABLES=sram)' \
	  'make rtl-run'           'Save one SIM_TRACE/SIM_CONFIG RTL run with run details (RTL_RUN_ROOT=, _NAME=, _REPLACE=1, _TRACE_MANIFEST=)' \
	  'make quick'             'Checks for the changed files; not the full regression' \
	  'make view'              'Open TEST waveform in Verdi' \
	  'make sv-lint'           'Lint SystemVerilog with Verible' \
	  'make sv-format'         'Format SystemVerilog with Verible, in place' \
	  'make sv-format-check'   'Fail if sv-format would change a file' \
	  'make clean'             'Remove build/ and runs/' \
	  'make help'              'Show this help'
	@printf '\n%s\n' 'Simulation defaults:'
	@printf '  %-24s  %s\n' \
	  'TEST'       'smoke (also: pkg_check, dpi_check, line_trace)' \
	  'SEED'       '0' \
	  'WAVES'      '1' \
	  'SIM_ARGS'   '(empty)' \
	  'SIM_CONFIG' 'configs/default.yml (model-linked tests)' \
	  'SIM_TRACE'  'workloads/tests/producer-consumer-v1.trace'
	@printf '\n%s\n' 'Tool paths: VCS_HOME, VERDI_HOME, SNPSLMD_LICENSE_FILE, VERIBLE_FORMAT, VERIBLE_LINT, VALGRIND (mk/env.mk)'

venv: $(VENV)/.installed

$(VENV)/.installed: requirements.txt
	$(BASE_PYTHON) -m venv $(VENV)
	PYTHONPATH= $(VENV)/bin/pip install --quiet --disable-pip-version-check -r requirements.txt
	@touch $@

check: $(VENV)/.installed
	$(PYTHON) scripts/check_docs.py

# Checks chosen from the files changed since the last commit; see scripts/quick_check.py.
quick: | $(VENV)/.installed
	@$(PYTHON) scripts/quick_check.py

dirs:
	@mkdir -p build runs

clean:
	rm -rf build runs
