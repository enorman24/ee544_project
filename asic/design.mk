# Shared rules for the Sky130 synthesis designs under asic/ (the ee477 Hammer
# flow from `make hammer-flow`; Genus on UW ECE lab hosts only). Each design
# folder's Makefile sets DESIGN_TOP and DESIGN_SOURCES and includes this file;
# its cfg/dgc.yml is the run configuration whose generated dgc_cfg_pkg sizes the
# RTL. Run make in the design folder with .venv/bin first on PATH and
# PYTHONPATH empty.
#
#   make syn       synthesis (Genus), reports in $(OBJ_DIR)/syn-rundir/reports/
#   make timing    reg-to-reg and input-to-reg paths and power, from the
#                  synthesized database, in $(OBJ_DIR)/syn-rundir/reports/extra/
REPO_DIR := $(realpath ../..)
DESIGN := $(notdir $(CURDIR))
# TOP_DIR must be set here, not on the make command line (mk/hammer.mk).
TOP_DIR := $(REPO_DIR)/third_party/ee477-hammer-cad
OBJ_DIR := $(REPO_DIR)/build/asic/$(DESIGN)
DGC_CONFIG := cfg/dgc.yml
DGC_CFG_SV := $(REPO_DIR)/build/model/dgc_cfg_sv
DGC_CFG_PKG := $(OBJ_DIR)/dgc_cfg_pkg.sv
DGC_SRC_YML := $(OBJ_DIR)/src.yml
INPUT_CFGS := $(REPO_DIR)/asic/syn.yml $(DGC_SRC_YML) $(OBJ_DIR)/top.yml
TB_CFGS :=
# The flow makes OBJ_DIR without -p, and build/asic/ may not exist yet.
$(shell mkdir -p $(OBJ_DIR))
HAMMER_SYN_DEPENDENCIES := $(DGC_CFG_PKG) $(REPO_DIR)/rtl/common/dgc_pkg.sv \
  $(addprefix $(REPO_DIR)/,$(DESIGN_SOURCES)) $(REPO_DIR)/asic/constraints.tcl

include $(TOP_DIR)/module_top.mk

# The flow writes the build-file list (hammer.d) from INPUT_CFGS, so the
# generated ones must exist first.
$(OBJ_DIR)/hammer.d: $(DGC_SRC_YML) $(OBJ_DIR)/top.yml $(DGC_CFG_PKG)

# Genus does not synthesize the SystemVerilog string type, so the package's
# CFG_SHA256 string (unused by the RTL) is left out; its header comment keeps
# the hash.
$(DGC_CFG_PKG): $(DGC_CONFIG)
	@test -x $(DGC_CFG_SV) || { echo "missing $(DGC_CFG_SV): run make model-build in $(REPO_DIR)"; exit 1; }
	$(DGC_CFG_SV) --config $< --sha256 $$(sha256sum < $< | cut -d' ' -f1) > $@.full
	grep -v 'localparam string CFG_SHA256' $@.full > $@ && rm $@.full

# The package must be read first; dgc_pkg reads it. DESIGN_SOURCES are
# relative to the repository.
$(DGC_SRC_YML): Makefile
	echo 'synthesis.inputs.input_files: [' > $@
	echo '  "$(DGC_CFG_PKG)",' >> $@
	echo '  "$(REPO_DIR)/rtl/common/dgc_pkg.sv",' >> $@
	$(foreach f,$(DESIGN_SOURCES),echo '  "$(REPO_DIR)/$(f)",' >> $@;)
	echo ']' >> $@

$(OBJ_DIR)/top.yml: Makefile
	echo 'synthesis.inputs.top_module: "$(DESIGN_TOP)"' > $@

.PHONY: timing
timing: $(OBJ_DIR)/syn-rundir/reports/extra/reg2reg.rpt

$(OBJ_DIR)/syn-rundir/reports/extra/reg2reg.rpt: $(OBJ_DIR)/syn-rundir/pre_write_outputs $(REPO_DIR)/asic/timing.tcl
	@mkdir -p $(@D)
	cd $(OBJ_DIR)/syn-rundir && . ./enter && \
	  $$GENUS_BIN -no_gui -files $(REPO_DIR)/asic/timing.tcl -log reports/extra/genus
