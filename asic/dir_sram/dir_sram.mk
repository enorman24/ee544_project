# The directory with SRAM tables (decision 0003 section 11) at headline's system
# (workloads-headline.yml: 5 agents, 16-line regions, 16-way tree_plru tables, its
# options), power-of-two tables at x1, synthesized with fakeram macros on the
# ee477 Sky130 Hammer flow (make hammer-flow; Genus on UW ECE lab hosts only), in
# the pattern of asic/table/table.mk. Four designs, cfg/<design>.yml each: line
# (32,768 entries), region (32,768), dual (16,384 + 8,192, no lazy merge) and pool
# (16,384, lazy merge). They are not at equal storage. Run from the repository
# with .venv/bin first on PATH and PYTHONPATH empty:
#
#   make -f asic/dir_sram/dir_sram.mk                    every design, 20 ns
#   make -f asic/dir_sram/dir_sram.mk DESIGNS=line DIR_SRAM_CLOCK_NS=2 \
#     DIR_SRAM_BUILD=<repo>/build/asic/dir_sram-2ns      one design at 2 ns
#
# Each design builds in DIR_SRAM_BUILD/<design>/, where its own make runs:
#
#   make -C build/asic/dir_sram/<design> -f <repo>/asic/dir_sram/dir_sram.mk DESIGN=<design> syn timing
#
# This file is not named Makefile, so a loop over asic/*/Makefile skips it.
DIR_SRAM_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO_DIR := $(abspath $(DIR_SRAM_DIR)/../..)
DIR_SRAM_BUILD ?= $(REPO_DIR)/build/asic/dir_sram
PY := $(REPO_DIR)/.venv/bin/python
# The clock (constraints.tcl reads it): 20 ns for area, 2 ns for paths.
DIR_SRAM_CLOCK_NS ?= 20
export DIR_SRAM_CLOCK_NS
DESIGN ?=
# The asic/table/points.py points whose fakeram shapes each design's tables use.
POINTS_line := line-s2048
POINTS_region := region-s2048
POINTS_dual := line-s1024 dualregion-s512
POINTS_pool := pool-s1024

ifeq ($(DESIGN),)

DESIGNS ?= line region dual pool

# Keeps going past a failed design, then fails if any did.
.PHONY: all
all:
	@failed=; for d in $(DESIGNS); do \
	  mkdir -p $(DIR_SRAM_BUILD)/$$d && \
	  $(MAKE) -C $(DIR_SRAM_BUILD)/$$d -f $(DIR_SRAM_DIR)/dir_sram.mk DESIGN=$$d syn timing \
	    || failed="$$failed $$d"; \
	done; \
	if [ -n "$$failed" ]; then echo "failed designs:$$failed"; exit 1; fi

else

# TOP_DIR must be set here, not on the make command line (mk/hammer.mk).
TOP_DIR := $(REPO_DIR)/third_party/ee477-hammer-cad
OBJ_DIR := $(DIR_SRAM_BUILD)/$(DESIGN)
DGC_CFG_SV := $(REPO_DIR)/build/model/dgc_cfg_sv
CONFIG := $(DIR_SRAM_DIR)/cfg/$(DESIGN).yml
CFG_PKG := $(OBJ_DIR)/dgc_cfg_pkg.sv
SOURCES := $(REPO_DIR)/rtl/common/dgc_pkg.sv $(REPO_DIR)/asic/table/dgc_sram_1rw.sv \
  $(REPO_DIR)/rtl/directory/dgc_line_dir.sv $(DIR_SRAM_DIR)/dgc_line_dir_sram_syn.sv
INPUT_CFGS := $(DIR_SRAM_DIR)/dir_sram.yml $(OBJ_DIR)/src.yml $(OBJ_DIR)/sram.yml
TB_CFGS :=
$(shell mkdir -p $(OBJ_DIR))
HAMMER_SYN_DEPENDENCIES := $(CFG_PKG) $(SOURCES) $(DIR_SRAM_DIR)/dir_sram.yml \
  $(DIR_SRAM_DIR)/constraints.tcl

include $(TOP_DIR)/module_top.mk

# The flow writes the build-file list (hammer.d) from INPUT_CFGS, so the
# generated ones must exist first.
$(OBJ_DIR)/hammer.d: $(OBJ_DIR)/src.yml $(OBJ_DIR)/sram.yml $(CFG_PKG)

# Genus does not synthesize the SystemVerilog string type, so the package's
# CFG_SHA256 string (unused by the RTL) is left out; its header comment keeps
# the hash.
$(CFG_PKG): $(CONFIG)
	@test -x $(DGC_CFG_SV) || { echo "missing $(DGC_CFG_SV): run make model-build in $(REPO_DIR)"; exit 1; }
	$(DGC_CFG_SV) --config $< --sha256 $$(sha256sum < $< | cut -d' ' -f1) > $@.full
	grep -v 'localparam string CFG_SHA256' $@.full > $@ && rm $@.full

# Every point's fakeram shape, one list.
$(OBJ_DIR)/sram.yml: $(REPO_DIR)/asic/table/points.py $(DIR_SRAM_DIR)/dir_sram.mk
	echo 'vlsi.inputs.sram_parameters:' > $@
	for p in $(POINTS_$(DESIGN)); do \
	  PYTHONPATH= $(PY) $< sram $$p | sed -e 's/^vlsi.inputs.sram_parameters: \[\(.*\)\]$$/  - \1/' >> $@; \
	done

# BaseJump's memory, whose shapes the flow swaps for macros, then the packages
# in the order they are read.
$(OBJ_DIR)/src.yml: $(DIR_SRAM_DIR)/dir_sram.mk
	echo 'synthesis.inputs.input_files: [' > $@
	$(foreach f,bsg_misc/bsg_defines.v bsg_misc/bsg_dff.v bsg_misc/bsg_dff_en.v \
	  bsg_misc/bsg_dff_en_bypass.v bsg_mem/bsg_mem_1rw_sync.v bsg_mem/bsg_mem_1rw_sync_synth.v, \
	  echo '  "$${bsg_root}/$(f)",' >> $@;)
	$(foreach f,$(CFG_PKG) $(SOURCES),echo '  "$(f)",' >> $@;)
	echo ']' >> $@
	echo 'synthesis.inputs.input_files_meta: [append, subst]' >> $@

.PHONY: timing
timing: $(OBJ_DIR)/syn-rundir/reports/extra/lookup.rpt

$(OBJ_DIR)/syn-rundir/reports/extra/lookup.rpt: $(OBJ_DIR)/syn-rundir/pre_write_outputs \
  $(DIR_SRAM_DIR)/timing.tcl
	@mkdir -p $(@D)
	cd $(OBJ_DIR)/syn-rundir && . ./enter && \
	  $$GENUS_BIN -no_gui -files $(DIR_SRAM_DIR)/timing.tcl -log reports/extra/genus

endif
