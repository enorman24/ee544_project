# CACTI 7 for directory-table area and energy estimates.
# Cloned at a pinned commit and built under build/, so `make clean` removes it
# and the next `make cacti` (or `make setup`) rebuilds it. CACTI reads its
# technology files relative to the working directory: run it from CACTI_DIR.
CACTI_REPO ?= https://github.com/HewlettPackard/cacti.git
CACTI_COMMIT ?= 1ffd8dfb10303d306ecd8d215320aea07651e878
CACTI_DIR ?= build/tools/cacti
CACTI ?= $(CACTI_DIR)/cacti

.PHONY: cacti

cacti: $(CACTI)

$(CACTI):
	@mkdir -p $(dir $(CACTI_DIR))
	test -d $(CACTI_DIR)/.git || git clone --quiet $(CACTI_REPO) $(CACTI_DIR)
	git -C $(CACTI_DIR) checkout --quiet $(CACTI_COMMIT)
	$(MAKE) -C $(CACTI_DIR) opt
