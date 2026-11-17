# Synthetic workload generators (workloads/generators/) and real-program traces
# (workloads/real/). Included by Makefile after model/model.mk; `make model-test`
# also runs workload-test.

WORKLOAD_PRESET ?= handoff-tiny
WORKLOAD_CONFIG ?= configs/default.yml
WORKLOAD_SEED ?= 0
WORKLOAD_ROOT ?= runs/workloads
WORKLOAD_SLOW ?= 0
# Full scoreboard check every N records in workload-run (1 = every record).
WORKLOAD_FULL_CHECK_EVERY ?= 1
WORKLOAD_TEST := $(PYTHON) workloads/generators/test_generators.py
REAL_TEST := $(PYTHON) workloads/real/test_real_trace.py

# make real-trace: program, its arguments, and where trace and manifest.json go.
# REAL_SCALESIM=1 takes the accelerator phases from SCALE-Sim, into their own directory.
REAL_PROGRAM ?= gemm_pipeline
REAL_ARGS ?= 32 4
REAL_CONFIG ?= configs/workloads/workloads-small.yml
REAL_SEED ?= 0
REAL_SCALESIM ?= 0
REAL_TRACE_DIR ?= runs/real/$(REAL_PROGRAM)$(if $(filter 1,$(REAL_SCALESIM)),-scalesim)
# make llama-trace: LLM decode with llama2.c. LLAMA_DIR holds the pinned run.c,
# stories260K.bin and tok512.bin, and LLAMA_CONFIG needs memory_bytes of at least
# 2 MiB (workloads/real/README.md, LLM decode); neither has a default. LLAMA_DIR
# also turns on the llama tests in workload-test. LLAMA_SCALESIM=0 keeps the CPU's kernels.
LLAMA_DIR ?=
LLAMA_CONFIG ?=
LLAMA_STEPS ?= 8
LLAMA_SAMPLER_SEED ?= 7
LLAMA_SCALESIM ?= 1
LLAMA_TRACE_DIR ?= runs/real/llama_decode$(if $(filter 1,$(LLAMA_SCALESIM)),-scalesim)

# User values reach recipes as exported variables quoted "$$VAR" (see model.mk).
workload-gen workload-run: export DGC_WL_PRESET = workloads/generators/presets/$(WORKLOAD_PRESET).yml
workload-gen workload-run: export DGC_WL_CONFIG = $(WORKLOAD_CONFIG)
workload-gen workload-run: export DGC_WL_SEED = $(WORKLOAD_SEED)
workload-gen workload-run: export DGC_WL_ROOT = $(WORKLOAD_ROOT)
workload-run workload-test: export DGC_MODEL_RUNNER = $(MODEL_RUNNER)
workload-run: export DGC_MODEL_BUILD_INFO = $(MODEL_RUNNER_INFO)
workload-run: export DGC_RUN_ROOT = $(MODEL_RUN_ROOT)
workload-run: export DGC_WL_FULL_CHECK_EVERY = $(WORKLOAD_FULL_CHECK_EVERY)
workload-test: export DGC_WORKLOAD_SLOW = $(WORKLOAD_SLOW)
real-trace: export DGC_REAL_PROGRAM = $(REAL_PROGRAM)
real-trace: export DGC_REAL_ARGS = $(REAL_ARGS)
real-trace: export DGC_REAL_CONFIG = $(REAL_CONFIG)
real-trace: export DGC_REAL_SEED = $(REAL_SEED)
real-trace: export DGC_REAL_TRACE_DIR = $(REAL_TRACE_DIR)
real-trace llama-trace: export DGC_CC = $(CC)
real-trace llama-trace: export DGC_VALGRIND = $(VALGRIND)
llama-trace workload-test: export DGC_LLAMA_INPUTS = $(LLAMA_DIR)
llama-trace: export DGC_LLAMA_CONFIG = $(LLAMA_CONFIG)
llama-trace: export DGC_LLAMA_STEPS = $(LLAMA_STEPS)
llama-trace: export DGC_LLAMA_SAMPLER_SEED = $(LLAMA_SAMPLER_SEED)
llama-trace: export DGC_REAL_SEED = $(REAL_SEED)
llama-trace: export DGC_LLAMA_TRACE_DIR = $(LLAMA_TRACE_DIR)

WORKLOAD_GENERATE = $(PYTHON) workloads/generators/generate.py --preset "$$DGC_WL_PRESET" \
  --config "$$DGC_WL_CONFIG" --seed "$$DGC_WL_SEED" --out-root "$$DGC_WL_ROOT"

.PHONY: workload-fetch workload-gen workload-run workload-test real-trace llama-trace
# Download the pinned input data for the spmv and bfs presets into workloads/data/.
workload-fetch: | $(VENV)/.installed
	$(PYTHON) workloads/generators/realdata.py

workload-gen: | $(VENV)/.installed
	$(WORKLOAD_GENERATE)

# Generate, then replay in the model with the manifest recorded in provenance.
workload-run: $(MODEL_RUNNER_INFO) | $(VENV)/.installed
	dir=$$($(WORKLOAD_GENERATE)) && echo "generated $$dir" && \
	$(PYTHON) scripts/run_model.py --binary "$$DGC_MODEL_RUNNER" --build-info "$$DGC_MODEL_BUILD_INFO" \
	  --config "$$DGC_WL_CONFIG" --trace "$$dir/trace" --trace-manifest "$$dir/manifest.json" \
	  --output-root "$$DGC_RUN_ROOT" --full-check-every "$$DGC_WL_FULL_CHECK_EVERY"

# Replays tiny presets and real traces through model_runner (and run_model.py,
# which needs the build details), so build them first.
# WORKLOAD_SLOW=1 also replays the small presets (about 10 minutes).
workload-test: $(MODEL_RUNNER_INFO) | $(VENV)/.installed
	$(WORKLOAD_TEST)
	$(REAL_TEST)

# Compile REAL_PROGRAM, trace it under Valgrind Lackey (the log streams through a
# pipe), and write trace and manifest.json into REAL_TRACE_DIR. REAL_ARGS are
# the program's arguments, split into words.
real-trace: | $(VENV)/.installed
	$(PYTHON) workloads/real/real_trace.py --program "$$DGC_REAL_PROGRAM" \
	  --config "$$DGC_REAL_CONFIG" --seed "$$DGC_REAL_SEED" --out-dir "$$DGC_REAL_TRACE_DIR" \
	  $(if $(filter 1,$(REAL_SCALESIM)),--scalesim) \
	  --cc "$$DGC_CC" --valgrind "$$DGC_VALGRIND" -- $$DGC_REAL_ARGS

# Decode LLAMA_STEPS tokens (sampler seed LLAMA_SAMPLER_SEED) under Lackey into
# LLAMA_TRACE_DIR, with the accelerator's GEMMs from SCALE-Sim. The downloads are
# untrusted, so Python runs isolated (-I).
llama-trace: | $(VENV)/.installed
	@test -n "$$DGC_LLAMA_INPUTS" -a -n "$$DGC_LLAMA_CONFIG" || { echo "llama-trace: set" \
	  "LLAMA_DIR and LLAMA_CONFIG (workloads/real/README.md, LLM decode)" >&2; exit 2; }
	$(PYTHON) -I workloads/real/real_trace.py --program llama_decode --inputs "$$DGC_LLAMA_INPUTS" \
	  --config "$$DGC_LLAMA_CONFIG" --seed "$$DGC_REAL_SEED" --out-dir "$$DGC_LLAMA_TRACE_DIR" \
	  $(if $(filter 1,$(LLAMA_SCALESIM)),--scalesim) \
	  --cc "$$DGC_CC" --valgrind "$$DGC_VALGRIND" -- "$$DGC_LLAMA_INPUTS/stories260K.bin" \
	  "$$DGC_LLAMA_INPUTS/tok512.bin" "$$DGC_LLAMA_STEPS" "$$DGC_LLAMA_SAMPLER_SEED"
