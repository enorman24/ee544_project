# Standalone C++17 model; no VCS headers, libraries or license required.
MODEL_BUILD_DIR ?= build/model
MODEL_CPPFLAGS := -Imodel/include
MODEL_CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Wpedantic
# main.cc is the CLI entry point, linked only into model_runner.
MODEL_SOURCES := $(filter-out model/src/main.cc,$(wildcard model/src/*.cc))
MODEL_OBJECTS := $(patsubst model/%.cc,$(MODEL_BUILD_DIR)/%.o,$(MODEL_SOURCES))
MODEL_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/parser_test.o
MODEL_TEST := $(MODEL_BUILD_DIR)/parser_test
MODEL_CORE_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/line_model_test.o
MODEL_CORE_TEST := $(MODEL_BUILD_DIR)/line_model_test
MODEL_REPLAY_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/replay_test.o
MODEL_REPLAY_TEST := $(MODEL_BUILD_DIR)/replay_test
# Replaces global operator new to inject one allocation failure; kept in its own
# binary so no other test runs with the replacement.
MODEL_POISON_TEST_OBJECT := $(MODEL_BUILD_DIR)/tests/poison_test.o
MODEL_POISON_TEST := $(MODEL_BUILD_DIR)/poison_test
MODEL_RUNNER_OBJECT := $(MODEL_BUILD_DIR)/src/main.o
MODEL_RUNNER := $(MODEL_BUILD_DIR)/model_runner
MODEL_RUNNER_INFO := $(MODEL_RUNNER).build.json
MODEL_TEST_FILTER ?=
MODEL_CORE_TEST_FILTER ?=
MODEL_REPLAY_TEST_FILTER ?=
MODEL_POISON_TEST_FILTER ?=
MODEL_CONFIG ?= configs/oct19-handoff.yml
MODEL_TRACE ?= workloads/fixtures/producer-consumer-v1.trace
MODEL_RUN_ROOT ?= runs/model
MODEL_TRACE_MANIFEST ?=

# Build identity: every object depends on a stamp hashing these inputs plus the
# compiler and flags. The stamp is checked on every invocation but rewritten
# only when its content changes, so unchanged inputs never force a rebuild.
MODEL_BUILD_STAMP := $(MODEL_BUILD_DIR)/build-inputs.json
MODEL_BUILD_INPUTS := $(sort $(wildcard model/include/dgc/*.hpp model/src/*.hpp model/src/*.cc \
                        model/tests/*.cc mk/local.mk)) Makefile model/model.mk mk/env.mk \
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

.PHONY: model-build model-test model-core-test model-replay-test model-poison-test \
        model-runner-test model-run model-build-inputs-check
model-build: $(MODEL_TEST) $(MODEL_CORE_TEST) $(MODEL_REPLAY_TEST) $(MODEL_POISON_TEST) \
             $(MODEL_RUNNER_INFO)

model-test: model-build
	$(MODEL_TEST) $(MODEL_TEST_FILTER)
	$(MODEL_CORE_TEST) $(MODEL_CORE_TEST_FILTER)
	$(MODEL_REPLAY_TEST) $(MODEL_REPLAY_TEST_FILTER)
	$(MODEL_POISON_TEST) $(MODEL_POISON_TEST_FILTER)
	$(PYTHON) scripts/test_model_runner.py
	$(WORKLOAD_TEST)

# The suite asserts that a repeated model-build is a no-op, so build it all first.
model-runner-test: model-build
	$(PYTHON) scripts/test_model_runner.py

model-run: $(MODEL_RUNNER_INFO)
	$(PYTHON) scripts/run_model.py --binary "$$DGC_MODEL_RUNNER" --build-info "$$DGC_MODEL_BUILD_INFO" \
	  --config "$$DGC_RUN_CONFIG" --trace "$$DGC_RUN_TRACE" --output-root "$$DGC_RUN_ROOT" \
	  $${DGC_RUN_TRACE_MANIFEST:+--trace-manifest "$$DGC_RUN_TRACE_MANIFEST"}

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

model-replay-test: $(MODEL_REPLAY_TEST)
	$(MODEL_REPLAY_TEST) $(MODEL_REPLAY_TEST_FILTER)

model-poison-test: $(MODEL_POISON_TEST)
	$(MODEL_POISON_TEST) $(MODEL_POISON_TEST_FILTER)

$(MODEL_TEST): $(MODEL_OBJECTS) $(MODEL_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_CORE_TEST): $(MODEL_OBJECTS) $(MODEL_CORE_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_REPLAY_TEST): $(MODEL_OBJECTS) $(MODEL_REPLAY_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_POISON_TEST): $(MODEL_OBJECTS) $(MODEL_POISON_TEST_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_RUNNER): $(MODEL_OBJECTS) $(MODEL_RUNNER_OBJECT)
	$(CXX) $(MODEL_CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(MODEL_BUILD_DIR)/%.o: model/%.cc $(MODEL_BUILD_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(MODEL_CPPFLAGS) $(CXXFLAGS) $(MODEL_CXXFLAGS) -MMD -MP -c $< -o $@

-include $(MODEL_OBJECTS:.o=.d) $(MODEL_TEST_OBJECT:.o=.d) $(MODEL_CORE_TEST_OBJECT:.o=.d) \
         $(MODEL_REPLAY_TEST_OBJECT:.o=.d) $(MODEL_POISON_TEST_OBJECT:.o=.d) \
         $(MODEL_RUNNER_OBJECT:.o=.d)
