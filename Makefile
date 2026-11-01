SHELL := /bin/sh
.DEFAULT_GOAL := help
ROOT := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

# All repository Python runs from .venv (created from requirements.txt).
BASE_PYTHON ?= python3
VENV := .venv
PYTHON := PYTHONPATH= $(VENV)/bin/python

include mk/env.mk
include tb/sim/vcs.mk
include model/model.mk

.PHONY: help venv check dirs clean

help:
	@printf '%s\n' \
	  'Available commands:' \
	  '  make venv       Create .venv and install requirements.txt' \
	  '  make check      Check local Markdown file links' \
	  '  make model-build Build the standalone C++17 model tests and runner' \
	  '  make model-test Run all model suites and runner integration tests' \
	  '  make model-core-test Run atomic line-core tests only' \
	  '  make model-replay-test Run scoreboard/replay/JSON tests only' \
	  '  make model-poison-test Run allocation-failure poisoning tests only' \
	  '  make model-runner-test Run Python runner/provenance tests only' \
	  '  make model-run  Replay MODEL_CONFIG/MODEL_TRACE; save a result in runs/model/' \
	  '  make dirs       Create ignored build/ and runs/ directories' \
	  '  make env        Show resolved tool paths and the license server' \
	  '  make sim-build  Compile TEST with VCS into build/vcs/TEST/' \
	  '  make sim        Compile if needed, run TEST in runs/TEST/, check PASS' \
	  '  make view       Open the last TEST waveform in Verdi' \
	  '  make clean      Remove build/ and runs/' \
	  '  make help       Display this help' \
	  '' \
	  'Variables: TEST=smoke SEED=0 WAVES=1 SIM_ARGS=' \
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
