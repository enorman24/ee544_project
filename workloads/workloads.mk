# Synthetic workload generators (workloads/generators/). Included by Makefile
# after model/model.mk; `make model-test` also runs workload-test.

WORKLOAD_PRESET ?= handoff-tiny
WORKLOAD_CONFIG ?= configs/oct19-handoff.yml
WORKLOAD_SEED ?= 0
WORKLOAD_ROOT ?= runs/workloads
WORKLOAD_SLOW ?= 0
WORKLOAD_TEST := $(PYTHON) workloads/generators/test_generators.py

# User values reach recipes as exported variables quoted "$$VAR" (see model.mk).
workload-gen workload-run: export DGC_WL_PRESET = workloads/generators/presets/$(WORKLOAD_PRESET).yml
workload-gen workload-run: export DGC_WL_CONFIG = $(WORKLOAD_CONFIG)
workload-gen workload-run: export DGC_WL_SEED = $(WORKLOAD_SEED)
workload-gen workload-run: export DGC_WL_ROOT = $(WORKLOAD_ROOT)
workload-run workload-test: export DGC_MODEL_RUNNER = $(MODEL_RUNNER)
workload-run: export DGC_MODEL_BUILD_INFO = $(MODEL_RUNNER_INFO)
workload-run: export DGC_RUN_ROOT = $(MODEL_RUN_ROOT)
workload-test: export DGC_WORKLOAD_SLOW = $(WORKLOAD_SLOW)

WORKLOAD_GENERATE = $(PYTHON) workloads/generators/generate.py --preset "$$DGC_WL_PRESET" \
  --config "$$DGC_WL_CONFIG" --seed "$$DGC_WL_SEED" --out-root "$$DGC_WL_ROOT"

.PHONY: workload-gen workload-run workload-test
workload-gen: | $(VENV)/.installed
	$(WORKLOAD_GENERATE)

# Generate, then replay in the model with the manifest recorded in provenance.
workload-run: $(MODEL_RUNNER_INFO) | $(VENV)/.installed
	dir=$$($(WORKLOAD_GENERATE)) && echo "generated $$dir" && \
	$(PYTHON) scripts/run_model.py --binary "$$DGC_MODEL_RUNNER" --build-info "$$DGC_MODEL_BUILD_INFO" \
	  --config "$$DGC_WL_CONFIG" --trace "$$dir/trace" --trace-manifest "$$dir/manifest.json" \
	  --output-root "$$DGC_RUN_ROOT"

# Replays tiny presets through model_runner, so build it first.
# WORKLOAD_SLOW=1 also replays the small presets (about 10 minutes).
workload-test: $(MODEL_RUNNER) | $(VENV)/.installed
	$(WORKLOAD_TEST)
