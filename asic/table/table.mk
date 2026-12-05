# Track S step A: each directory or agent table synthesized alone at its
# headline and MGD shapes (asic/table/points.py lists the points), with fakeram
# macros on the ee477 Sky130 Hammer flow (make hammer-flow; Genus on UW ECE lab
# hosts only). Run from the repository with .venv/bin first on PATH and
# PYTHONPATH empty:
#
#   make -f asic/table/table.mk                       every point, one at a time
#   make -f asic/table/table.mk POINTS="line-s2048"   the named points
#   make -f asic/table/table.mk TABLE_CLOCK_NS=5 TABLE_BUILD=<repo>/build/asic/table-5ns
#                                                     the same at a 5 ns clock
#
# Each point builds in build/asic/table/<point>/. Its own make runs in that
# folder, so the flow's hammer.log lands there too:
#
#   make -C build/asic/table/<point> -f <repo>/asic/table/table.mk POINT=<point> syn timing
#
# This file is not named Makefile, so a loop over asic/*/Makefile skips it.
TABLE_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO_DIR := $(abspath $(TABLE_DIR)/../..)
TABLE_BUILD ?= $(REPO_DIR)/build/asic/table
PY := $(REPO_DIR)/.venv/bin/python
# The clock (constraints.tcl reads it). At 20 ns every point meets timing and
# Genus sizes for area; a tighter clock, with its own TABLE_BUILD, makes Genus
# shorten each lookup path, so the paths compare across points.
TABLE_CLOCK_NS ?= 20
export TABLE_CLOCK_NS
POINT ?=

ifeq ($(POINT),)

POINTS ?= $(shell PYTHONPATH= $(PY) $(TABLE_DIR)/points.py names)

# Keeps going past a failed point, then fails if any did.
.PHONY: all
all:
	@failed=; for p in $(POINTS); do \
	  mkdir -p $(TABLE_BUILD)/$$p && \
	  $(MAKE) -C $(TABLE_BUILD)/$$p -f $(TABLE_DIR)/table.mk POINT=$$p syn timing \
	    || failed="$$failed $$p"; \
	done; \
	if [ -n "$$failed" ]; then echo "failed points:$$failed"; exit 1; fi

else

# TOP_DIR must be set here, not on the make command line (mk/hammer.mk).
TOP_DIR := $(REPO_DIR)/third_party/ee477-hammer-cad
OBJ_DIR := $(TABLE_BUILD)/$(POINT)
DGC_CFG_SV := $(REPO_DIR)/build/model/dgc_cfg_sv
# dgc_pkg reads the configuration package for its PLRU tree width; headline's
# 16 ways cover every point's tree.
HEADLINE_CONFIG := $(REPO_DIR)/configs/workloads/workloads-headline.yml
CFG_PKG := $(TABLE_BUILD)/dgc_cfg_pkg.sv
POINT_PKG := $(OBJ_DIR)/dgc_table_point_pkg.sv
SOURCES := $(REPO_DIR)/rtl/common/dgc_pkg.sv $(TABLE_DIR)/dgc_sram_1rw.sv \
  $(REPO_DIR)/rtl/directory/dgc_dir_table.sv $(TABLE_DIR)/dgc_dir_table_syn.sv
INPUT_CFGS := $(TABLE_DIR)/table.yml $(OBJ_DIR)/src.yml $(OBJ_DIR)/sram.yml
TB_CFGS :=
$(shell mkdir -p $(OBJ_DIR))
HAMMER_SYN_DEPENDENCIES := $(CFG_PKG) $(POINT_PKG) $(SOURCES) $(TABLE_DIR)/table.yml \
  $(TABLE_DIR)/constraints.tcl

include $(TOP_DIR)/module_top.mk

# The flow writes the build-file list (hammer.d) from INPUT_CFGS, so the
# generated ones must exist first.
$(OBJ_DIR)/hammer.d: $(OBJ_DIR)/src.yml $(OBJ_DIR)/sram.yml $(CFG_PKG) $(POINT_PKG)

# Genus does not synthesize the SystemVerilog string type, so the package's
# CFG_SHA256 string (unused by the RTL) is left out; its header comment keeps
# the hash.
$(CFG_PKG): $(HEADLINE_CONFIG)
	@test -x $(DGC_CFG_SV) || { echo "missing $(DGC_CFG_SV): run make model-build in $(REPO_DIR)"; exit 1; }
	$(DGC_CFG_SV) --config $< --sha256 $$(sha256sum < $< | cut -d' ' -f1) > $@.full
	grep -v 'localparam string CFG_SHA256' $@.full > $@ && rm $@.full

$(POINT_PKG): $(TABLE_DIR)/points.py
	PYTHONPATH= $(PY) $< pkg $(POINT) > $@

$(OBJ_DIR)/sram.yml: $(TABLE_DIR)/points.py
	PYTHONPATH= $(PY) $< sram $(POINT) > $@

# BaseJump's memory, whose shapes the flow swaps for macros, then the packages
# in the order they are read.
$(OBJ_DIR)/src.yml: $(TABLE_DIR)/table.mk
	echo 'synthesis.inputs.input_files: [' > $@
	$(foreach f,bsg_misc/bsg_defines.v bsg_misc/bsg_dff.v bsg_misc/bsg_dff_en.v \
	  bsg_misc/bsg_dff_en_bypass.v bsg_mem/bsg_mem_1rw_sync.v bsg_mem/bsg_mem_1rw_sync_synth.v, \
	  echo '  "$${bsg_root}/$(f)",' >> $@;)
	$(foreach f,$(CFG_PKG) $(POINT_PKG) $(SOURCES),echo '  "$(f)",' >> $@;)
	echo ']' >> $@
	echo 'synthesis.inputs.input_files_meta: [append, subst]' >> $@

.PHONY: timing
timing: $(OBJ_DIR)/syn-rundir/reports/extra/lookup.rpt

$(OBJ_DIR)/syn-rundir/reports/extra/lookup.rpt: $(OBJ_DIR)/syn-rundir/pre_write_outputs $(TABLE_DIR)/timing.tcl
	@mkdir -p $(@D)
	cd $(OBJ_DIR)/syn-rundir && . ./enter && \
	  $$GENUS_BIN -no_gui -files $(TABLE_DIR)/timing.tcl -log reports/extra/genus

endif
