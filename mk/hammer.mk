# The ee477 Hammer flow for Sky130 synthesis (Cadence Genus and Innovus through the
# course's tool file, so it runs only on UW ECE lab hosts with the course licenses).
# It is cloned into the git-ignored third_party/, which `make clean` leaves alone;
# delete that folder to clone it again at the same commits.
#
# The flow's own `make install-tools` is not used: it pulls each tool's branch head
# and runs `pip3 install --user pyyaml`. Here every repository is pinned to the
# commit the flow was tested at, and Hammer runs from the project .venv, which
# already has PyYAML. The flow expects its tools inside its directory (git-ignored
# there) and basejump_stl beside it.
#
# A design's Makefile sets TOP_DIR to this flow inside the file: TOP_DIR given on
# the make command line also overrides bsg_fakeram's own TOP_DIR, and SRAM
# generation then fails. Run it with .venv/bin first on PATH and PYTHONPATH empty.
HAMMER_FLOW_DIR ?= third_party/ee477-hammer-cad
HAMMER_BASEJUMP_DIR ?= third_party/basejump_stl

HAMMER_FLOW_REPO := https://github.com/bsg-external/ee477-hammer-cad.git
HAMMER_FLOW_COMMIT := 88e6892600ff14b9af1c64f9a2b83b12ccb65f30
HAMMER_REPO := https://github.com/bsg-external/hammer.git
HAMMER_COMMIT := 8c47e55a2901d355a4aadc9d26b81ccd3b38482a
HAMMER_CADENCE_REPO := https://github.com/bsg-external/hammer-cadence-plugins.git
HAMMER_CADENCE_COMMIT := 0faa556bb75001a2f16e81e6961959de79ca287d
HAMMER_BSG_REPO := https://github.com/bsg-external/hammer-bsg-plugins.git
HAMMER_BSG_COMMIT := ece798d09faaa2d027f6e91bc3db2e637825cc2d
FAKERAM_REPO := https://github.com/bespoke-silicon-group/bsg_fakeram.git
FAKERAM_COMMIT := b34a0fe91fa1c6cb23a21d299cc694ad7fcbad69
BASEJUMP_REPO := https://github.com/bespoke-silicon-group/basejump_stl.git
BASEJUMP_COMMIT := ee7dc1d6e54c62d8cf4ce3542fd6ba5c95072c1a

# $(1) repository, $(2) directory, $(3) commit.
define hammer_clone
test -d $(2)/.git || git clone --quiet $(1) $(2)
git -C $(2) checkout --quiet $(3)
git -C $(2) submodule update --quiet --init --recursive
endef

.PHONY: hammer-flow

# The flow's Makefile skips its pip step when .pyyaml_touch exists, so it also
# marks the setup finished.
hammer-flow: $(HAMMER_FLOW_DIR)/.pyyaml_touch

$(HAMMER_FLOW_DIR)/.pyyaml_touch:
	@mkdir -p $(dir $(HAMMER_FLOW_DIR))
	$(call hammer_clone,$(HAMMER_FLOW_REPO),$(HAMMER_FLOW_DIR),$(HAMMER_FLOW_COMMIT))
	$(call hammer_clone,$(HAMMER_REPO),$(HAMMER_FLOW_DIR)/hammer,$(HAMMER_COMMIT))
	$(call hammer_clone,$(HAMMER_CADENCE_REPO),$(HAMMER_FLOW_DIR)/hammer-cadence-plugins,$(HAMMER_CADENCE_COMMIT))
	$(call hammer_clone,$(HAMMER_BSG_REPO),$(HAMMER_FLOW_DIR)/hammer-bsg-plugins,$(HAMMER_BSG_COMMIT))
	$(call hammer_clone,$(FAKERAM_REPO),$(HAMMER_FLOW_DIR)/bsg_fakeram,$(FAKERAM_COMMIT))
	# basejump_stl's history is large; fetch only the pinned commit.
	test -d $(HAMMER_BASEJUMP_DIR)/.git || git init --quiet $(HAMMER_BASEJUMP_DIR)
	git -C $(HAMMER_BASEJUMP_DIR) fetch --quiet --depth 1 $(BASEJUMP_REPO) $(BASEJUMP_COMMIT)
	git -C $(HAMMER_BASEJUMP_DIR) checkout --quiet $(BASEJUMP_COMMIT)
	# Builds the CACTI copy bsg_fakeram uses to size its SRAM blocks.
	$(MAKE) -C $(HAMMER_FLOW_DIR)/bsg_fakeram tools
	touch $@

# Sky130 synthesis of the RTL as it is (flip-flop tables), one asic/ folder per
# design; see asic/design.mk. TOP_DIR is set in each design's Makefile.
ASIC_DESIGNS ?= $(patsubst asic/%/Makefile,%,$(wildcard asic/dir_*/Makefile asic/cache_*/Makefile))

.PHONY: asic-syn
asic-syn: $(HAMMER_FLOW_DIR)/.pyyaml_touch $(MODEL_CFG_SV)
	@failed=; for d in $(ASIC_DESIGNS); do \
	  PATH=$(CURDIR)/.venv/bin:$$PATH PYTHONPATH= $(MAKE) -C asic/$$d syn && \
	  PATH=$(CURDIR)/.venv/bin:$$PATH PYTHONPATH= $(MAKE) -C asic/$$d timing || failed="$$failed $$d"; \
	done; test -z "$$failed" || { echo "asic-syn failed:$$failed"; exit 1; }
