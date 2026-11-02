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

.PHONY: help venv check dirs clean

help:
	@printf '%s\n' \
	  'Available commands:' \
	  '  make venv       Create .venv and install requirements.txt' \
	  '  make check      Check local Markdown file links' \
	  '  make model-build Build the standalone C++17 model tests and runner' \
	  '  make model-test Run all model suites, runner and workload-generator tests' \
	  '  make model-core-test Run atomic line-core tests only' \
	  '  make model-replay-test Run scoreboard/replay/JSON tests only' \
	  '  make model-poison-test Run allocation-failure poisoning tests only' \
	  '  make model-cfg-sv-test Run dgc_cfg_sv (config to SV package) tests only' \
	  '  make model-dpi-test Run DPI adapter tests (no VCS) only' \
	  '  make model-runner-test Run Python runner/provenance tests only' \
	  '  make model-run  Replay MODEL_CONFIG/MODEL_TRACE [MODEL_TRACE_MANIFEST]; save a result in runs/model/' \
	  '  make workload-gen Generate WORKLOAD_PRESET with WORKLOAD_CONFIG/SEED into runs/workloads/' \
	  '  make workload-run Generate as workload-gen, then replay it with the manifest in provenance' \
	  '  make workload-test Run workload-generator tests only (WORKLOAD_SLOW=1 adds small presets)' \
	  '  make dirs       Create ignored build/ and runs/ directories' \
	  '  make env        Show resolved tool paths and the license server' \
	  '  make sim-build  Compile TEST with VCS into build/vcs/TEST/ (model-linked: TEST/<config>-<sha8>/)' \
	  '  make sim        Compile if needed, run TEST in runs/TEST/, check PASS (TEST=smoke, pkg_check, dpi_check, line_fixture)' \
	  '  make line-rtl-test Run line_fixture on every line-mode fixture trace with its config' \
	  '  make rtl-test   Full RTL regression: flow checks, fixtures, tiny presets x seeds (RTL_TEST_FILTER=)' \
	  '  make view       Open the last TEST waveform in Verdi' \
	  '  make clean      Remove build/ and runs/' \
	  '  make help       Display this help' \
	  '' \
	  'Variables: TEST=smoke SEED=0 WAVES=1 SIM_ARGS=' \
	  '  Model-linked TESTs: SIM_CONFIG=configs/oct19-handoff.yml' \
	  '  SIM_TRACE=workloads/fixtures/producer-consumer-v1.trace' \
	  'Tool paths: VCS_HOME, VERDI_HOME, SNPSLMD_LICENSE_FILE (see mk/env.mk)'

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
