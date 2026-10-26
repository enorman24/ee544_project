# VCS compile/run settings. Included by the top-level Makefile.

# TEST selects tb/sim/<TEST>/, which provides <TEST>.f (sources relative to the
# repository root), an optional <TEST>_dpi.cc, and a top module named <TEST>_tb.
TEST ?= smoke
SEED ?= 0
WAVES ?= 1
SIM_ARGS ?=

SIM_SRC_DIR := tb/sim/$(TEST)
SIM_FILELIST := $(SIM_SRC_DIR)/$(TEST).f
SIM_TOP := $(TEST)_tb
SIM_DPI_SRCS := $(wildcard $(SIM_SRC_DIR)/*.cc)
SIM_SOURCES := $(shell sed -e 's/\#.*//' $(SIM_FILELIST) 2>/dev/null)

SIM_BUILD_DIR := build/vcs/$(TEST)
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

VCS_FLAGS := -full64 -sverilog -assert svaext -timescale=1ns/1ps \
  -debug_access+all -kdb -top $(SIM_TOP) $(WAVE_DEFINE) \
  -CFLAGS "-std=c++17 -Wall -Wextra"

SIM_RUN_FLAGS := +ntb_random_seed=$(SEED) $(if $(filter 1,$(WAVES)),+waves) $(SIM_ARGS)

.PHONY: sim sim-build view env

sim-build: $(SIMV)

$(SIMV): $(SIM_FILELIST) $(SIM_SOURCES) $(SIM_DPI_SRCS) tb/sim/vcs.mk mk/env.mk
	@test -x "$(VCS)" || { echo "VCS not found at $(VCS); set VCS_HOME" >&2; exit 1; }
	@mkdir -p $(SIM_BUILD_DIR)
	$(VCS) $(VCS_FLAGS) -Mdir=$(SIM_BUILD_DIR)/csrc -o $(SIMV) \
	  -f $(SIM_FILELIST) $(SIM_DPI_SRCS) -l $(SIM_BUILD_DIR)/compile.log

# A run passes only if the testbench prints the PASS token; simv's exit status
# alone does not distinguish every failure mode.
sim: $(SIMV)
	@rm -rf $(SIM_RUN_DIR) && mkdir -p $(SIM_RUN_DIR)
	cd $(SIM_RUN_DIR) && $(abspath $(SIMV)) $(SIM_RUN_FLAGS) -l sim.log
	@grep -q '^DGC_RESULT: PASS' $(SIM_LOG) \
	  && echo "$(TEST): PASS (log: $(SIM_LOG))" \
	  || { echo "$(TEST): FAIL (log: $(SIM_LOG))" >&2; exit 1; }

view:
	@test -f $(SIM_RUN_DIR)/$(WAVE_FILE) || { echo "No $(SIM_RUN_DIR)/$(WAVE_FILE); run make sim TEST=$(TEST) first" >&2; exit 1; }
	cd $(SIM_RUN_DIR) && $(VERDI) -dbdir $(abspath $(SIMV)).daidir -ssf $(WAVE_FILE)

env:
	@echo "VCS_HOME             = $(VCS_HOME)"
	@echo "VERDI_HOME           = $(VERDI_HOME)"
	@echo "SNPSLMD_LICENSE_FILE = $(SNPSLMD_LICENSE_FILE)"
	@test -x "$(VCS)" && echo "vcs                  = found" || echo "vcs                  = MISSING ($(VCS))"
	@test -x "$(VERDI)" && echo "verdi                = found" || echo "verdi                = MISSING (waves fall back to VCD)"
	@echo "c++                  = $$($(CXX) --version | head -n 1)"
