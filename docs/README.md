# Design documentation

Each specification states its status at the top. Line, region, and dual rules are
accepted and implemented in the model and RTL; software rules are accepted and
implemented in the model only. The realism rules of
[0007](decisions/0007-realism-pass.md) are accepted, and each status says which of
them are implemented.

**Specifications: what the code must do**

- [Protocol](protocol.md): behavior that the model and RTL must agree on.
- [Trace format](trace-format.md): common workload and synchronization inputs.
- [Configuration](configuration.md): versioned geometry and mode inputs.
- [Metrics](metrics.md): measurement definitions and comparison constraints.

**Coding standards**

- [lowRISC style guides](style-guides/README.md): local, unedited copy of upstream
  commit 9c15ff5 (CC-BY 4.0), for RTL and testbench code.

**Why**

- [Decisions](decisions/README.md): rationale for consequential design choices.

**Current state**

- [Tasks](tasks.md): current state, open decisions, and the running log.
- [Proposal](proposal.md): project scope, deliverables, and timeline.
- [Improvements](../IMPROVEMENTS.md): the ranked list of future work, with
  Elliot's choices and the phases.
- [Results](../results/README.md): curated results and their findings.

**History: not current truth**

- [Plans](plans/) and the [task log](task-log/): plans and older log entries. They
  use the names of their time. A plan is live only if [Tasks](tasks.md) links to it
  under Now.

## Where information goes

| Information | Home |
| --- | --- |
| Behavior the model and RTL must follow | The specification above |
| Why a consequential choice was made | A [decision](decisions/README.md) |
| Subsystem detail, tool use, known quirks | The README beside the code |
| Current state, open questions, everything agents did | [Tasks](tasks.md), then the [task log](task-log/) |
| A plan spanning sessions | One file in [plans/](plans/), linked from Now |
| Future work, ranked, and which items Elliot chose | [IMPROVEMENTS.md](../IMPROVEMENTS.md) |
| Curated results and what they show | [results/README.md](../results/README.md) |
| Handoffs and temporary notes | [Tasks](tasks.md) or the session scratchpad |

## Change these together

Change an interface in its owner first, then in everything that follows it.

| Interface | Owner | Must follow |
| --- | --- | --- |
| Config field | [configuration.md](configuration.md) | [config.hpp](../model/include/dgc/config.hpp), [config.cc](../model/src/config.cc), [cfg_sv.cc](../model/tools/cfg_sv.cc), [result.cc](../model/src/result.cc), [dgc_dpi.cc](../tb/dpi/dgc_dpi.cc), [pkg_check_tb.sv](../tb/sim/pkg_check/pkg_check_tb.sv), [line_trace_tb.sv](../tb/sim/line_trace/line_trace_tb.sv), [run_model.py](../scripts/run_model.py), [compare_modes.py](../scripts/compare_modes.py), [generate.py](../workloads/generators/generate.py), [configs/](../configs/README.md) |
| Trace format | [trace-format.md](trace-format.md) | [trace.hpp](../model/include/dgc/trace.hpp), [trace.cc](../model/src/trace.cc), [dgtrace.py](../workloads/generators/dgtrace.py), [test traces](../workloads/tests/README.md) |
| Protocol transition | [protocol.md](protocol.md) | [coherence_model.cc](../model/src/coherence_model.cc), [invariants.cc](../model/src/invariants.cc), [directory](../rtl/directory/dgc_line_dir.sv), [cache](../rtl/cache/dgc_line_cache.sv), [SVA](../tb/assertions/README.md), [test traces](../workloads/tests/README.md) |
| Channel message | [dgc_pkg.sv](../rtl/common/dgc_pkg.sv), [0003](decisions/0003-line-rtl-interface.md) | [directory](../rtl/directory/dgc_line_dir.sv), [cache](../rtl/cache/dgc_line_cache.sv), [top](../rtl/common/dgc_line_top.sv), [memory](../tb/agents/dgc_tb_mem.sv), [SVA](../tb/assertions/README.md), [line_trace_tb.sv](../tb/sim/line_trace/line_trace_tb.sv), [pkg_check_tb.sv](../tb/sim/pkg_check/pkg_check_tb.sv) |
| Counter | [metrics.md](metrics.md) | [metrics.hpp](../model/include/dgc/metrics.hpp), [metrics.cc](../model/src/metrics.cc), [result.cc](../model/src/result.cc), [dgc_line_counters.sv](../rtl/common/dgc_line_counters.sv), [dgc_dpi.cc](../tb/dpi/dgc_dpi.cc), [line_trace_tb.sv](../tb/sim/line_trace/line_trace_tb.sv), [dpi_check_tb.sv](../tb/sim/dpi_check/dpi_check_tb.sv), [run_model.py](../scripts/run_model.py) |
| Model-only counter | [metrics.md](metrics.md#model-only-counters) | [metrics.hpp](../model/include/dgc/metrics.hpp), [metrics.cc](../model/src/metrics.cc), [replay.cc](../model/src/replay.cc), [result.cc](../model/src/result.cc), [run_model.py](../scripts/run_model.py), [test_model_runner.py](../scripts/test_model_runner.py), [compare_modes.py](../scripts/compare_modes.py), and any `Event` field it reads (such as `found_entry`, `found_region_owner`, `found_region_present`) in [coherence_model.hpp](../model/include/dgc/coherence_model.hpp) and where [coherence_model.cc](../model/src/coherence_model.cc) sets it; never the DPI or RTL |
| DPI API | [dgc_dpi.hpp](../tb/dpi/dgc_dpi.hpp) | [dgc_dpi.cc](../tb/dpi/dgc_dpi.cc), [dgc_dpi_pkg.sv](../tb/dpi/dgc_dpi_pkg.sv), [dgc_dpi_test.cc](../tb/dpi/dgc_dpi_test.cc), [line_trace_tb.sv](../tb/sim/line_trace/line_trace_tb.sv), [dpi_check_tb.sv](../tb/sim/dpi_check/dpi_check_tb.sv), [pkg_check_tb.sv](../tb/sim/pkg_check/pkg_check_tb.sv) |
| Real-trace markers and placement | [workloads/real/README.md](../workloads/real/README.md) | [real_trace.py](../workloads/real/real_trace.py), [scalesim_kernel.py](../workloads/real/scalesim_kernel.py), [gemm_pipeline.c](../workloads/real/gemm_pipeline.c), [llama_decode.c](../workloads/real/llama_decode.c), [golden.trace](../workloads/real/golden.trace), [test_real_trace.py](../workloads/real/test_real_trace.py) |
| Result JSON | [metrics.md](metrics.md#model-result-format-v1) | [result.hpp](../model/include/dgc/result.hpp), [result.cc](../model/src/result.cc), [run_model.py](../scripts/run_model.py), [test_model_runner.py](../scripts/test_model_runner.py), and for the RTL's `latency_cycles` fields [dgc_dpi.cc](../tb/dpi/dgc_dpi.cc) |

Tests beside each file usually need updating too. The build only partly guards
these links: VCS's generated `vc_hdrs.h` catches a DPI type or argument mismatch,
not a packed width, and `pkg_check` compares config fields across C++ and SV.
