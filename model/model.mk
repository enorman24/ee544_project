# Standalone C++17 model; no VCS headers, libraries or license required.
MODEL_BUILD_DIR ?= build/model
MODEL_CPPFLAGS := -Imodel/include
MODEL_CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Wpedantic
# main.cc is the CLI entry point, linked only into model_runner.
MODEL_SOURCES := $(filter-out model/src/main.cc,$(wildcard model/src/*.cc))
MODEL_OBJECTS := $(patsubst model/%.cc,$(MODEL_BUILD_DIR)/%.o,$(MODEL_SOURCES))
MODEL_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/parser_test.o
MODEL_TEST := $(MODEL_BUILD_DIR)/parser_test
MODEL_CORE_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/coherence_model_test.o
MODEL_CORE_TEST := $(MODEL_BUILD_DIR)/coherence_model_test
MODEL_REPLAY_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/replay_test.o
MODEL_REPLAY_TEST := $(MODEL_BUILD_DIR)/replay_test
MODEL_RUNNER_OBJECT := $(MODEL_BUILD_DIR)/src/main.o
MODEL_RUNNER := $(MODEL_BUILD_DIR)/model_runner
MODEL_RUNNER_INFO := $(MODEL_RUNNER).build.json
# dgc_cfg_sv generates the RTL configuration package. Its sources live in
# model/tools/ so MODEL_SOURCES (also linked into VCS) never picks up its main.
MODEL_CFG_SV_OBJECT := $(MODEL_BUILD_DIR)/tools/cfg_sv.o
MODEL_CFG_SV_MAIN_OBJECT := $(MODEL_BUILD_DIR)/tools/cfg_sv_main.o
MODEL_CFG_SV := $(MODEL_BUILD_DIR)/dgc_cfg_sv
MODEL_CFG_SV_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/cfg_sv_test.o
MODEL_CFG_SV_TEST := $(MODEL_BUILD_DIR)/cfg_sv_test
# The DPI-C adapter (tb/dpi/) is built and tested here too, without VCS. VCS
# compiles tb/dpi/dgc_dpi.cc itself for simulation (tb/sim/vcs.mk).
MODEL_DPI_OBJECT := $(MODEL_BUILD_DIR)/dpi/dgc_dpi.o
MODEL_DPI_TEST_OBJECT := $(MODEL_BUILD_DIR)/dpi/dgc_dpi_test.o
MODEL_DPI_TEST := $(MODEL_BUILD_DIR)/dgc_dpi_test
MODEL_DPI_TEST_DIR := $(MODEL_BUILD_DIR)/dpi-test
MODEL_DPI_PRESETS := handoff-tiny bulk_shared-tiny gemm-tiny llm_decode-tiny
MODEL_TEST_FILTER ?=
MODEL_CORE_TEST_FILTER ?=
MODEL_REPLAY_TEST_FILTER ?=
MODEL_CFG_SV_TEST_FILTER ?=
MODEL_DPI_TEST_FILTER ?=
MODEL_CONFIG ?= configs/default.yml
MODEL_TRACE ?= workloads/tests/producer-consumer-v1.trace
MODEL_RUN_ROOT ?= runs/model
MODEL_TRACE_MANIFEST ?=
# Off by default: warm-up records, time-series window, and the event log (any nonempty value).
MODEL_WARMUP_RECORDS ?= 0
MODEL_TIMESERIES_EVERY ?= 0
MODEL_EVENT_LOG ?=

# Build identity: every object depends on a stamp hashing these inputs plus the
# compiler and flags. The stamp is checked on every invocation but rewritten
# only when its content changes, so unchanged inputs never force a rebuild.
MODEL_BUILD_STAMP := $(MODEL_BUILD_DIR)/build-inputs.json
MODEL_BUILD_INPUTS := $(sort $(wildcard model/include/dgc/*.hpp model/src/*.hpp model/src/*.cc \
                        model/tools/*.hpp model/tools/*.cc model/tests/*.cc \
                        tb/dpi/*.hpp tb/dpi/*.cc mk/local.mk)) Makefile model/model.mk mk/env.mk \
                      scripts/model_build_info.py scripts/run_model.py \
                      docs/protocol.md docs/configuration.md docs/trace-format.md docs/metrics.md \
                      docs/decisions/0002-line-mode-acceptance.md
MODEL_COMPILE_FLAGS = $(CPPFLAGS) $(MODEL_CPPFLAGS) $(CXXFLAGS) $(MODEL_CXXFLAGS)
MODEL_LINK_FLAGS = $(MODEL_CXXFLAGS) $(LDFLAGS) $(LDLIBS)

# User-supplied paths and flags reach recipes as exported environment variables
# quoted "$$VAR", so spaces and quotes in them are never parsed by the shell.
model-test model-runner-test model-run: export DGC_MODEL_RUNNER = $(MODEL_RUNNER)
model-test model-runner-test model-run: export DGC_MODEL_BUILD_INFO = $(MODEL_RUNNER_INFO)
model-run: export DGC_RUN_CONFIG = $(MODEL_CONFIG)
model-run: export DGC_RUN_TRACE = $(MODEL_TRACE)
model-run: export DGC_RUN_ROOT = $(MODEL_RUN_ROOT)
model-run: export DGC_RUN_TRACE_MANIFEST = $(MODEL_TRACE_MANIFEST)
$(MODEL_BUILD_STAMP): export DGC_CXX = $(CXX)
$(MODEL_BUILD_STAMP): export DGC_COMPILE_FLAGS = $(MODEL_COMPILE_FLAGS)
$(MODEL_BUILD_STAMP): export DGC_LINK_FLAGS = $(MODEL_LINK_FLAGS)

.PHONY: model-build model-test model-core-test model-replay-test \
        model-cfg-sv-test model-dpi-test model-runner-test model-run model-build-inputs-check
model-build: $(MODEL_TEST) $(MODEL_CORE_TEST) $(MODEL_REPLAY_TEST) \
             $(MODEL_CFG_SV) $(MODEL_CFG_SV_TEST) $(MODEL_DPI_TEST) $(MODEL_RUNNER_INFO)

# The DPI test's presets group needs the tiny-preset traces (seed 0), generated
# fresh into the build directory on every run; any generator failure fails it.
MODEL_DPI_TEST_RUN = rm -rf $(MODEL_DPI_TEST_DIR) && mkdir -p $(MODEL_DPI_TEST_DIR)/traces && \
  traces= && for p in $(MODEL_DPI_PRESETS); do \
    d=$$($(PYTHON) workloads/generators/generate.py --preset workloads/generators/presets/$$p.yml \
      --config configs/default.yml --seed 0 --out-root $(MODEL_DPI_TEST_DIR)/traces) || exit 1; \
    traces="$$traces $$d/trace"; done && \
  DGC_DPI_TEST_TRACES="$$traces" DGC_DPI_TEST_DIR=$(MODEL_DPI_TEST_DIR) $(MODEL_DPI_TEST) $(MODEL_DPI_TEST_FILTER)

# The replay test's bypass-properties, sectored-properties, region-buffer-properties, region-buffer-equivalence,
# region-fill-properties, dual-fill-properties, dual-variant-properties, resync-properties, split-filter-properties,
# bloom-properties,
# non-inclusive-properties, oracle-properties, occupancy-properties, region-probe-properties,
# region-victim-choice-properties, skew-properties, broadcast-equivalence, accel-properties,
# mixed-accel-equalities, mixed-accel-properties, role-properties and switch-properties groups also
# replay random-tiny traces
# (seeds 1-3 on two agents, 1-2 on four), generated fresh the same way.
MODEL_REPLAY_TEST_DIR := $(MODEL_BUILD_DIR)/replay-test
MODEL_REPLAY_TEST_RUN = rm -rf $(MODEL_REPLAY_TEST_DIR) && mkdir -p $(MODEL_REPLAY_TEST_DIR) && \
  traces= && for c in configs/default.yml:1 configs/default.yml:2 configs/default.yml:3 \
    configs/dual/dual-a4.yml:1 configs/dual/dual-a4.yml:2; do \
    d=$$($(PYTHON) workloads/generators/generate.py --preset workloads/generators/presets/random-tiny.yml \
      --config $${c%:*} --seed $${c\#\#*:} --out-root $(MODEL_REPLAY_TEST_DIR)) || exit 1; \
    traces="$$traces $$d/trace"; done && \
  DGC_REPLAY_TEST_TRACES="$$traces" $(MODEL_REPLAY_TEST) $(MODEL_REPLAY_TEST_FILTER)

model-test: model-build
	$(MODEL_TEST) $(MODEL_TEST_FILTER)
	$(MODEL_CORE_TEST) $(MODEL_CORE_TEST_FILTER)
	$(MODEL_REPLAY_TEST_RUN)
	$(MODEL_CFG_SV_TEST) $(MODEL_CFG_SV_TEST_FILTER)
	$(MODEL_DPI_TEST_RUN)
	$(PYTHON) scripts/test_model_runner.py
	$(PYTHON) scripts/test_compare_modes.py
	$(PYTHON) scripts/test_plot_results.py
	$(PYTHON) scripts/viz/test_viz.py
	$(PYTHON) scripts/test_rtl_test.py
	$(PYTHON) scripts/test_latency_estimate.py
	$(PYTHON) scripts/test_cacti_estimate.py
	$(PYTHON) scripts/test_rtl_latency.py
	$(WORKLOAD_TEST)
	$(REAL_TEST)

# The model must build and run without a simulator license. This hides the VCS
# and Verdi paths, and uses its own build directory so that nothing compiled with
# them is reused.
.PHONY: model-only-test
model-only-test:
	$(MAKE) --no-print-directory model-test MODEL_BUILD_DIR=build/model-only \
	  VCS_HOME=/nonexistent VERDI_HOME=/nonexistent

# The suite asserts that a repeated model-build is a no-op, so build it all first.
model-runner-test: model-build
	$(PYTHON) scripts/test_model_runner.py

model-run: $(MODEL_RUNNER_INFO)
	$(PYTHON) scripts/run_model.py --binary "$$DGC_MODEL_RUNNER" --build-info "$$DGC_MODEL_BUILD_INFO" \
	  --config "$$DGC_RUN_CONFIG" --trace "$$DGC_RUN_TRACE" --output-root "$$DGC_RUN_ROOT" \
	  $${DGC_RUN_TRACE_MANIFEST:+--trace-manifest "$$DGC_RUN_TRACE_MANIFEST"} \
	  --warmup-records $(MODEL_WARMUP_RECORDS) --timeseries-every $(MODEL_TIMESERIES_EVERY) \
	  $(if $(MODEL_EVENT_LOG),--event-log)

model-build-inputs-check: ;

$(MODEL_BUILD_STAMP): model-build-inputs-check | $(VENV)/.installed
	@mkdir -p $(@D)
	@$(PYTHON) scripts/model_build_info.py inputs --output $@ --cxx "$$DGC_CXX" \
	  "--compile-flags=$$DGC_COMPILE_FLAGS" "--link-flags=$$DGC_LINK_FLAGS" $(MODEL_BUILD_INPUTS)

# Fails, leaving no manifest, if any input changed while compiling.
$(MODEL_RUNNER_INFO): $(MODEL_RUNNER) $(MODEL_BUILD_STAMP)
	$(PYTHON) scripts/model_build_info.py finalize --inputs $(MODEL_BUILD_STAMP) \
	  --binary $(MODEL_RUNNER) --output $@

model-core-test: $(MODEL_CORE_TEST)
	$(MODEL_CORE_TEST) $(MODEL_CORE_TEST_FILTER)

model-replay-test: $(MODEL_REPLAY_TEST) | $(VENV)/.installed
	$(MODEL_REPLAY_TEST_RUN)

model-cfg-sv-test: $(MODEL_CFG_SV_TEST)
	$(MODEL_CFG_SV_TEST) $(MODEL_CFG_SV_TEST_FILTER)

model-dpi-test: $(MODEL_DPI_TEST) | $(VENV)/.installed
	$(MODEL_DPI_TEST_RUN)

$(MODEL_TEST): $(MODEL_OBJECTS) $(MODEL_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_CORE_TEST): $(MODEL_OBJECTS) $(MODEL_CORE_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_REPLAY_TEST): $(MODEL_OBJECTS) $(MODEL_REPLAY_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_RUNNER): $(MODEL_OBJECTS) $(MODEL_RUNNER_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_CFG_SV): $(MODEL_OBJECTS) $(MODEL_CFG_SV_OBJECT) $(MODEL_CFG_SV_MAIN_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_CFG_SV_TEST): $(MODEL_OBJECTS) $(MODEL_CFG_SV_OBJECT) $(MODEL_CFG_SV_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_DPI_TEST): $(MODEL_OBJECTS) $(MODEL_DPI_OBJECT) $(MODEL_DPI_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_BUILD_DIR)/dpi/%.o: tb/dpi/%.cc $(MODEL_BUILD_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(MODEL_CPPFLAGS) $(CXXFLAGS) $(MODEL_CXXFLAGS) -MMD -MP -c $< -o $@

$(MODEL_BUILD_DIR)/%.o: model/%.cc $(MODEL_BUILD_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(MODEL_CPPFLAGS) $(CXXFLAGS) $(MODEL_CXXFLAGS) -MMD -MP -c $< -o $@

-include $(MODEL_OBJECTS:.o=.d) $(MODEL_TEST_OBJECT:.o=.d) $(MODEL_CORE_TEST_OBJECT:.o=.d) \
         $(MODEL_REPLAY_TEST_OBJECT:.o=.d) \
         $(MODEL_RUNNER_OBJECT:.o=.d) $(MODEL_CFG_SV_OBJECT:.o=.d) \
         $(MODEL_CFG_SV_MAIN_OBJECT:.o=.d) $(MODEL_CFG_SV_TEST_OBJECT:.o=.d) \
         $(MODEL_DPI_OBJECT:.o=.d) $(MODEL_DPI_TEST_OBJECT:.o=.d)
