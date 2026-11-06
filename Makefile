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

.PHONY: help venv check dirs clean

help:
	@printf '%s\n' 'Available commands:'
	@printf '  %-24s  %s\n' \
	  'make venv'              'Create .venv and install dependencies' \
	  'make check'             'Check Markdown links' \
	  'make model-build'       'Build model tests and runner' \
	  'make model-test'        'Run all model and workload tests' \
	  'make model-only-test'   'Run model-test with VCS and Verdi paths hidden' \
	  'make model-core-test'   'Test line coherence logic' \
	  'make model-replay-test' 'Test data scoreboard, replay and JSON' \
	  'make model-poison-test' 'Test allocation-failure handling' \
	  'make model-cfg-sv-test' 'Test config-to-SystemVerilog conversion' \
	  'make model-dpi-test'    'Test DPI adapter (no VCS)' \
	  'make model-runner-test' 'Test runner and saved run details' \
	  'make model-run'         'Replay MODEL_TRACE with MODEL_CONFIG' \
	  'make workload-gen'      'Generate WORKLOAD_PRESET with WORKLOAD_CONFIG/SEED' \
	  'make workload-run'      'Generate and replay a workload' \
	  'make workload-test'     'Test generators (WORKLOAD_SLOW=1 adds small presets)' \
	  'make dirs'              'Create build/ and runs/' \
	  'make env'               'Show tool paths and license server' \
	  'make sim-build'         'Compile TEST with VCS' \
	  'make sim'               'Build and run TEST; check PASS' \
	  'make line-rtl-test'     'Run all line-mode RTL test traces' \
	  'make rtl-test'          'Run full RTL regression (RTL_TEST_FILTER=)' \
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
	@printf '\n%s\n' 'Tool paths: VCS_HOME, VERDI_HOME, SNPSLMD_LICENSE_FILE, VERIBLE_FORMAT, VERIBLE_LINT (mk/env.mk)'

venv: $(VENV)/.installed

$(VENV)/.installed: requirements.txt
	$(BASE_PYTHON) -m venv $(VENV)
	PYTHONPATH= $(VENV)/bin/pip install --quiet --disable-pip-version-check -r requirements.txt
	@touch $@

check: $(VENV)/.installed
	$(PYTHON) scripts/check_docs.py

dirs:
	@mkdir -p build runs

clean:
	rm -rf build runs
