SHELL := /bin/sh
.DEFAULT_GOAL := help
PYTHON ?= python3

.PHONY: help check dirs

help:
	@printf '%s\n' \
	  'Available commands:' \
	  '  make check  Check local Markdown file links (Python 3.8+)' \
	  '  make dirs   Create ignored build/ and runs/ directories' \
	  '  make help   Display this help' \
	  '' \
	  'Model, RTL, sweep, and plot targets will be added with their implementations.'

check:
	$(PYTHON) scripts/check_docs.py

dirs:
	@mkdir -p build runs
