SHELL := /bin/sh
.DEFAULT_GOAL := help
PYTHON ?= python3
ROOT := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

include mk/env.mk
include tb/sim/vcs.mk

.PHONY: help check dirs clean

help:
	@printf '%s\n' \
	  'Available commands:' \
	  '  make check      Check local Markdown file links (Python 3.8+)' \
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

check:
	$(PYTHON) scripts/check_docs.py

dirs:
	@mkdir -p build runs

clean:
	rm -rf build runs
