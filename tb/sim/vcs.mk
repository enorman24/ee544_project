# VCS compile/run settings. Included by the top-level Makefile after
# model/model.mk, whose MODEL_SOURCES and MODEL_CFG_SV are used below.

# TEST selects tb/sim/<TEST>/, which provides <TEST>.f (sources relative to the
# repository root), optional *.cc DPI-C sources, and a top module named <TEST>_tb.
# A test directory that also contains a file named uses-model is model-linked;
# see below.
TEST ?= smoke
SEED ?= 0
WAVES ?= 1
SIM_ARGS ?=
# Model-linked tests only. Paths are relative to the repository root and must
# not contain spaces.
SIM_CONFIG ?= configs/default.yml
SIM_TRACE ?= workloads/tests/producer-consumer-v1.trace
# SIM_DEBUG=1 builds with VCS debug access and Verdi's database, for waves and
# make view. The regression (scripts/rtl_test.py) builds with SIM_DEBUG=0, which
# compiles faster, under build/vcs-nodebug/, so neither flavor reuses the other's
# simv.
SIM_DEBUG ?= 1
# SIM_SLOT_SVA=0 defines DGC_NO_SLOT_SVA, which leaves out the RTL's per-slot and
# per-set assertions, for headline-size runs only (README.md). Those simvs build
# under a root of their own, so the regression never reuses one.
SIM_SLOT_SVA ?= 1
# SIM_TABLES=sram stores the directory's tables in one-port memories, simulated
# by rtl/directory/dgc_sram_1rw.sv (decision 0003 section 11; the define
# DGC_SRAM_TABLES), under a build root of its own; flops (the default) keeps
# flip-flop tables, the build of record. SIM_TABLES=fakeram, run once and not in
# the regression, is sram with the synthesis memory (asic/table/dgc_sram_1rw.sv)
# over fakeram's own models from an asic/dir_sram/dir_sram.mk build's SRAM
# generator (SIM_FAKERAM_DIR), and without the per-record memory check, which
# reads the behavioral model (DGC_FAKERAM_TABLES).
SIM_TABLES ?= flops
ifeq ($(filter flops sram fakeram,$(SIM_TABLES)),)
$(error SIM_TABLES must be flops, sram or fakeram, not '$(SIM_TABLES)')
endif
SIM_BUILD_ROOT := $(if $(filter 0,$(SIM_DEBUG)),build/vcs-nodebug,build/vcs)$(if $(filter 0,$(SIM_SLOT_SVA)),-no-slot-sva)$(if $(filter-out flops,$(SIM_TABLES)),-$(SIM_TABLES))

SIM_SRC_DIR := tb/sim/$(TEST)
SIM_FILELIST := $(SIM_SRC_DIR)/$(TEST).f
SIM_TOP := $(TEST)_tb
# Further top-level modules, one per line in tb/sim/<TEST>/extra-tops (bindfiles).
SIM_EXTRA_TOPS := $(shell cat $(SIM_SRC_DIR)/extra-tops 2>/dev/null)
SIM_DPI_SRCS := $(wildcard $(SIM_SRC_DIR)/*.cc)
SIM_SOURCES := $(shell sed -e 's/\#.*//' $(SIM_FILELIST) 2>/dev/null)
SIM_BUILD_DIR := $(SIM_BUILD_ROOT)/$(TEST)
SIM_PRE_SOURCES :=
SIM_EXTRA_DEPS :=
SIM_PLUSARGS :=

# Model-linked tests:
# - build in build/vcs/<TEST>/<config-stem>-<sha8>/ (build/vcs-nodebug/ with
#   SIM_DEBUG=0), keyed by SIM_CONFIG's content, so switching or editing the
#   config recompiles;
# - compile the generated dgc_cfg_pkg.sv first, then <TEST>.f;
# - link the model library (MODEL_SOURCES) and the adapter tb/dpi/dgc_dpi.cc
#   as DPI-C sources, then check the generated vc_hdrs.h prototypes against
#   tb/dpi/dgc_dpi.hpp;
# - pass absolute +config= and +trace= paths to simv, which runs in runs/<TEST>/.
ifneq ($(wildcard $(SIM_SRC_DIR)/uses-model),)
# Empty if SIM_CONFIG is missing; the package rule below then names the file.
SIM_CONFIG_KEY := $(shell { sha256sum < '$(SIM_CONFIG)'; } 2>/dev/null | cut -c1-8)
SIM_BUILD_DIR := $(SIM_BUILD_ROOT)/$(TEST)/$(basename $(notdir $(SIM_CONFIG)))-$(SIM_CONFIG_KEY)
SIM_CFG_PKG := $(SIM_BUILD_DIR)/dgc_cfg_pkg.sv
SIM_PRE_SOURCES := $(SIM_CFG_PKG)
# VCS compiles C sources inside its own build directory: use absolute paths.
SIM_DPI_SRCS += $(abspath $(MODEL_SOURCES) tb/dpi/dgc_dpi.cc)
SIM_EXTRA_DEPS := $(SIM_CFG_PKG) $(MODEL_SOURCES) \
  $(wildcard model/include/dgc/*.hpp model/src/*.hpp tb/dpi/*.hpp)
# vc_hdrs.h holds VCS's C prototypes for every DPI import. Force-including it
# into the adapter makes any type or argument-count mismatch with dgc_dpi.hpp
# a compile error. It can't see packed widths (every bit [N-1:0] becomes
# const svBitVecVal*), missing imports or inout versus output; dpi_check and
# the adapter's nbytes check cover the line width.
SIM_DPI_HDR_CHECK = $(CXX) -std=c++17 -fsyntax-only -I$(VCS_HOME)/include -Imodel/include \
  -include $(SIM_BUILD_DIR)/vc_hdrs.h tb/dpi/dgc_dpi.cc
SIM_PLUSARGS := +config=$(abspath $(SIM_CONFIG)) +trace=$(abspath $(SIM_TRACE))

# The package is replaced only when its text changes, so a model rebuild that
# leaves it identical (any doc in MODEL_BUILD_INPUTS, a touched config) does
# not recompile VCS. The generator therefore reruns, quietly, on such builds.
$(SIM_CFG_PKG): $(SIM_CONFIG) $(MODEL_CFG_SV)
	@mkdir -p $(@D)
	@sha=$$(sha256sum < '$(SIM_CONFIG)' | cut -d' ' -f1) && \
	  $(MODEL_CFG_SV) --config '$(SIM_CONFIG)' --sha256 $$sha > $@.tmp \
	  || { rm -f $@.tmp; rmdir $(@D) 2>/dev/null; exit 1; }
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; \
	  else mv $@.tmp $@ && echo "dgc_cfg_sv: wrote $@ from $(SIM_CONFIG)"; fi
endif

# SIM_TABLES=fakeram: the test's file list without the behavioral memory, then
# BaseJump's memory, the generator's swap to the macros and their models (whose
# specify blocks need +notimingcheck).
SIM_VCS_FILELIST := $(SIM_FILELIST)
SIM_FAKERAM_FLAGS :=
SIM_FAKERAM_SOURCES :=
ifeq ($(SIM_TABLES),fakeram)
SIM_FAKERAM_DIR ?= build/asic/dir_sram/line/sram_generator-rundir
SIM_BSG_DIR := third_party/basejump_stl
SIM_VCS_FILELIST := $(SIM_BUILD_DIR)/$(TEST)-fakeram.f
SIM_FAKERAM_FLAGS := +define+DGC_FAKERAM_TABLES +notimingcheck \
  +incdir+$(SIM_BSG_DIR)/bsg_misc +incdir+$(SIM_BSG_DIR)/hard/fakeram
SIM_FAKERAM_SOURCES := asic/table/dgc_sram_1rw.sv \
  $(addprefix $(SIM_BSG_DIR)/,bsg_misc/bsg_dff.v bsg_misc/bsg_dff_en.v bsg_misc/bsg_dff_en_bypass.v \
    bsg_mem/bsg_mem_1rw_sync_synth.v) \
  $(SIM_FAKERAM_DIR)/generated_v/bsg_mem_1rw_sync_all.v \
  $(filter-out %.bb.v,$(wildcard $(SIM_FAKERAM_DIR)/results/*/fakeram_d*.v))
SIM_EXTRA_DEPS += $(SIM_FAKERAM_SOURCES)
$(SIM_VCS_FILELIST): $(SIM_FILELIST)
	@mkdir -p $(@D)
	grep -v '^rtl/directory/dgc_sram_1rw.sv$$' $< > $@
endif

# VCS compiles every DPI-C source into one csrc/ directory by file name.
ifneq ($(words $(SIM_DPI_SRCS)),$(words $(sort $(notdir $(SIM_DPI_SRCS)))))
$(error DPI-C sources for TEST=$(TEST) share a file name: $(SIM_DPI_SRCS))
endif

SIMV := $(SIM_BUILD_DIR)/simv
SIM_RUN_DIR := runs/$(TEST)
SIM_LOG := $(SIM_RUN_DIR)/sim.log

# Prefer FSDB for Verdi; fall back to VCD when Verdi is not installed.
ifneq ($(wildcard $(VERDI)),)
WAVE_DEFINE := +define+DGC_FSDB
WAVE_FILE := waves.fsdb
else
WAVE_DEFINE :=
WAVE_FILE := waves.vcd
endif

# $fsdbDumpvars needs what -debug_access and -kdb link in, so SIM_DEBUG=0 leaves
# out the FSDB define too (make sim refuses WAVES=1 there).
VCS_DEBUG_FLAGS := $(if $(filter 0,$(SIM_DEBUG)),,-debug_access+all -kdb $(WAVE_DEFINE))
VCS_FLAGS := -full64 -sverilog -assert svaext -timescale=1ns/1ps \
  $(VCS_DEBUG_FLAGS) $(if $(filter 0,$(SIM_SLOT_SVA)),+define+DGC_NO_SLOT_SVA) \
  $(if $(filter-out flops,$(SIM_TABLES)),+define+DGC_SRAM_TABLES) $(SIM_FAKERAM_FLAGS) \
  $(addprefix -top ,$(SIM_TOP) $(SIM_EXTRA_TOPS)) \
  -CFLAGS "-std=c++17 -Wall -Wextra -I$(ROOT)/model/include"

# SIM_ARGS come first: simv uses the first matching plusarg, so SIM_ARGS can
# override +config=/+trace=.
SIM_RUN_FLAGS := +ntb_random_seed=$(SEED) $(if $(filter 1,$(WAVES)),+waves) $(SIM_ARGS) $(SIM_PLUSARGS)

.PHONY: sim sim-build view env

sim-build: $(SIMV)

# VCS ignores C++ headers twice over: its "design hasn't changed" check
# (simv.daidir/.vcs.timestamp) and its csrc/ makefile both look only at the
# .cc files. A header change therefore removes every VCS product (the
# generated package stays) and VCS compiles from scratch. VCS leaves simv
# untouched when it has nothing to relink; the final touch stops Make from
# rerunning it every time.
# VCS can also drop the SV sources from .vcs.timestamp after a C-only relink
# and then ignore later SV edits ("The design hasn't changed"). Make already
# decided something changed, so the timestamp is removed and VCS re-checks
# everything; unchanged objects are still reused.
$(SIMV): $(SIM_VCS_FILELIST) $(SIM_SOURCES) $(SIM_DPI_SRCS) $(SIM_EXTRA_DEPS) \
  $(wildcard $(SIM_SRC_DIR)/extra-tops) tb/sim/vcs.mk mk/env.mk
	@test -x "$(VCS)" || { echo "VCS not found at $(VCS); set VCS_HOME" >&2; exit 1; }
	@mkdir -p $(SIM_BUILD_DIR)
	$(if $(filter %.hpp,$?),rm -rf $(SIM_BUILD_DIR)/csrc $(SIM_BUILD_DIR)/simv.daidir $(SIMV))
	@rm -f $(SIM_BUILD_DIR)/simv.daidir/.vcs.timestamp
	$(VCS) $(VCS_FLAGS) -Mdir=$(SIM_BUILD_DIR)/csrc -o $(SIMV) \
	  $(SIM_PRE_SOURCES) -f $(SIM_VCS_FILELIST) $(SIM_FAKERAM_SOURCES) $(SIM_DPI_SRCS) \
	  -l $(SIM_BUILD_DIR)/compile.log
	$(if $(SIM_DPI_HDR_CHECK),$(SIM_DPI_HDR_CHECK) || { rm -f $(SIMV); exit 1; })
	@touch $@

# One regression or make sim at a time (AGENTS.md "Concurrent agents"): sim and
# line-rtl-test take scripts/rtl_test.py's two locks, per user in /tmp and per
# checkout in build/, without waiting, then rerun themselves inside them with
# SIM_LOCKED=1, before anything compiles. make -n only prints, so it skips them.
# The tests set SIM_LOCKS to files of their own.
SIM_LOCKS ?= /tmp/dgc-rtl-test-$(shell id -u).lock build/.rtl-test.lock
SIM_LOCK_HELD := 75
.PHONY: sim line-rtl-test rtl-run

# make rtl-run: SIM_TRACE and SIM_CONFIG through TEST=line_trace at seed SEED,
# saved by scripts/rtl_run.py as RTL_RUN_ROOT/<name>/result.json with its run
# details (docs/metrics.md, Saved RTL results). It always builds with
# SIM_DEBUG=0, sharing the regression's simv, and never touches runs/line_trace/.
# The name defaults to <UTC time>-<trace>-<config>-seed<SEED>; an existing run
# directory is replaced only with RTL_RUN_REPLACE=1.
RTL_RUN_ROOT ?= runs/rtl-run
RTL_RUN_NAME ?=
RTL_RUN_REPLACE ?= 0
RTL_RUN_TRACE_MANIFEST ?=
# Recorded in the run details.
RTL_RUN_VARIABLES := SIM_CONFIG SIM_TRACE SEED SIM_SLOT_SVA SIM_TABLES RTL_RUN_ROOT RTL_RUN_NAME RTL_RUN_REPLACE \
  RTL_RUN_TRACE_MANIFEST
# The $(SIMV) rule's prerequisites, hashed into the run details.
SIM_BUILD_INPUTS = $(SIM_FILELIST) $(SIM_SOURCES) $(SIM_DPI_SRCS) $(SIM_EXTRA_DEPS) \
  $(wildcard $(SIM_SRC_DIR)/extra-tops) tb/sim/vcs.mk mk/env.mk

ifeq ($(SIM_LOCKED)$(findstring n,$(firstword -$(MAKEFLAGS))),)
sim line-rtl-test:
	@mkdir -p build
	@flock -n -E $(SIM_LOCK_HELD) $(word 1,$(SIM_LOCKS)) flock -n -E $(SIM_LOCK_HELD) $(word 2,$(SIM_LOCKS)) \
	  $(MAKE) --no-print-directory $@ SIM_LOCKED=1 || { status=$$?; \
	  test $$status -ne $(SIM_LOCK_HELD) || echo "$@: not running: a regression or make sim holds $(SIM_LOCKS)" >&2; \
	  exit $$status; }

rtl-run:
	@mkdir -p build
	@flock -n -E $(SIM_LOCK_HELD) $(word 1,$(SIM_LOCKS)) flock -n -E $(SIM_LOCK_HELD) $(word 2,$(SIM_LOCKS)) \
	  $(MAKE) --no-print-directory $@ SIM_LOCKED=1 TEST=line_trace SIM_DEBUG=0 || { status=$$?; \
	  test $$status -ne $(SIM_LOCK_HELD) || echo "$@: not running: a regression or make sim holds $(SIM_LOCKS)" >&2; \
	  exit $$status; }
else
# rtl_run.py builds the simv itself (make sim-build), so a build failure is
# also saved, and checks the inputs did not change during the build.
rtl-run:
	@test "$(TEST)$(SIM_DEBUG)" = line_trace0 || { echo "rtl-run: needs TEST=line_trace SIM_DEBUG=0" >&2; exit 2; }
	@$(PYTHON) scripts/rtl_run.py --config '$(SIM_CONFIG)' --trace '$(SIM_TRACE)' --seed '$(SEED)' \
	  --root '$(RTL_RUN_ROOT)' $(if $(RTL_RUN_NAME),--name '$(RTL_RUN_NAME)') \
	  $(if $(filter 1,$(RTL_RUN_REPLACE)),--replace) \
	  $(if $(RTL_RUN_TRACE_MANIFEST),--trace-manifest '$(RTL_RUN_TRACE_MANIFEST)') \
	  --simv '$(SIMV)' --config-package '$(SIM_CFG_PKG)' --vcs '$(VCS)' --vcs-flags '$(VCS_FLAGS)' \
	  --build-inputs '$(SIM_BUILD_INPUTS)' \
	  $(foreach v,$(RTL_RUN_VARIABLES),--make-variable '$(v)=$($(v))')

# A run passes only if the testbench prints the PASS token; simv's exit status
# alone does not distinguish every failure mode.
# simv.path records which build made the run, for view: model-linked tests
# share runs/<TEST>/ across configs.
sim: $(SIMV)
	@test "$(SIM_DEBUG)$(WAVES)" != 01 || { echo "WAVES=1 needs SIM_DEBUG=1" >&2; exit 1; }
	@rm -rf $(SIM_RUN_DIR) && mkdir -p $(SIM_RUN_DIR)
	@echo '$(abspath $(SIMV))' > $(SIM_RUN_DIR)/simv.path
	cd $(SIM_RUN_DIR) && $(abspath $(SIMV)) $(SIM_RUN_FLAGS) -l sim.log
	@grep -q '^DGC_RESULT: PASS' $(SIM_LOG) \
	  && echo "$(TEST): PASS (log: $(SIM_LOG))" \
	  || { echo "$(TEST): FAIL (log: $(SIM_LOG))" >&2; exit 1; }

# Line-RTL regression: every committed line-mode trace with its config, through
# TEST=line_trace. The producer/consumer test trace touches one line; the
# eviction test trace covers releases and directory replacement. Each run
# replaces runs/line_trace/, so a failure stops the loop with its log intact.
LINE_RTL_CASES := configs/default.yml:workloads/tests/producer-consumer-v1.trace \
  configs/line/line-evict.yml:workloads/tests/line-evict-v1.trace \
  configs/default.yml:workloads/tests/line-boundary-v1.trace

line-rtl-test:
	@set -e; for c in $(LINE_RTL_CASES); do \
	  $(MAKE) --no-print-directory sim TEST=line_trace WAVES=0 SEED=$(SEED) \
	    SIM_CONFIG=$${c%%:*} SIM_TRACE=$${c#*:}; \
	done

endif

# Full RTL regression: flow checks, the line, region and dual test traces and
# the tiny presets on several configs, several seeds each; see scripts/rtl_test.py.
# Logs and summary.json go to runs/rtl-test/, or for a subset (a tier other than
# full, a mode, seeds or a filter) to runs/rtl-test-subset/ or RTL_TEST_OUT.
# RTL_TEST_JOBS is the most jobs at once: auto (8, fewer on a busy machine) or 1-8.
# RTL_TEST_CASE_JOBS (1-8, at most RTL_TEST_JOBS) is the most simulations at once.
RTL_TEST_TIER ?= full
RTL_TEST_MODE ?=
RTL_TEST_SEEDS ?=
RTL_TEST_FILTER ?=
RTL_TEST_JOBS ?= auto
RTL_TEST_CASE_JOBS ?= 2
RTL_TEST_OUT ?=
# RTL_TEST_TABLES=sram: the SRAM-table build (SIM_TABLES above), into runs/rtl-test-sram/.
RTL_TEST_TABLES ?= flops
.PHONY: rtl-test
rtl-test:
	@$(PYTHON) scripts/rtl_test.py --tables $(RTL_TEST_TABLES) -j $(RTL_TEST_JOBS) \
	  --case-jobs $(RTL_TEST_CASE_JOBS) --tier $(RTL_TEST_TIER) \
	  $(if $(RTL_TEST_MODE),--mode $(RTL_TEST_MODE)) $(if $(RTL_TEST_SEEDS),--seeds $(RTL_TEST_SEEDS)) \
	  $(if $(RTL_TEST_FILTER),--filter '$(RTL_TEST_FILTER)') $(if $(RTL_TEST_OUT),--out '$(RTL_TEST_OUT)')

# RTL latency across modes (scripts/rtl_latency.py): the experiment's presets on
# the RTL in every compared mode it runs at make compare's equal-storage capacities, in
# rtl-test's pool and under its locks; latency.md and latency.csv go to RTL_LATENCY_OUT.
RTL_LATENCY_EXPERIMENT ?= configs/experiments/rtl-latency-tiny.yml
RTL_LATENCY_SEEDS ?= 1,2,3
# RTL_LATENCY_TABLES=sram: the SRAM-table build, skipping the modes it rejects.
RTL_LATENCY_TABLES ?= flops
RTL_LATENCY_OUT ?= runs/rtl-latency$(if $(filter sram,$(RTL_LATENCY_TABLES)),-sram)
.PHONY: rtl-latency
rtl-latency:
	@$(PYTHON) scripts/rtl_latency.py --experiment '$(RTL_LATENCY_EXPERIMENT)' --seeds $(RTL_LATENCY_SEEDS) \
	  --case-jobs $(RTL_TEST_CASE_JOBS) --tables $(RTL_LATENCY_TABLES) --out '$(RTL_LATENCY_OUT)'

view:
	@test -f $(SIM_RUN_DIR)/$(WAVE_FILE) || { echo "No $(SIM_RUN_DIR)/$(WAVE_FILE); run make sim TEST=$(TEST) first" >&2; exit 1; }
	@test -f $(SIM_RUN_DIR)/simv.path || { echo "No $(SIM_RUN_DIR)/simv.path; rerun make sim TEST=$(TEST)" >&2; exit 1; }
	cd $(SIM_RUN_DIR) && $(VERDI) -dbdir "$$(cat simv.path).daidir" -ssf $(WAVE_FILE)

env:
	@echo "VCS_HOME             = $(VCS_HOME)"
	@echo "VERDI_HOME           = $(VERDI_HOME)"
	@echo "SNPSLMD_LICENSE_FILE = $(SNPSLMD_LICENSE_FILE)"
	@test -x "$(VCS)" && echo "vcs                  = found" || echo "vcs                  = MISSING ($(VCS))"
	@test -x "$(VERDI)" && echo "verdi                = found" || echo "verdi                = MISSING (waves fall back to VCD)"
	@echo "c++                  = $$($(CXX) --version | head -n 1)"
