#pragma once

#include "dgc/replay.hpp"

#include <ostream>
#include <vector>

namespace dgc {

// One record's measured clock edges in an RTL run: where the cache accepted its
// request (issue) and where the driver accepted its completion.
struct RecordCycles {
    Op op{Op::Read};
    std::uint64_t issue{};
    std::uint64_t completion{};
};

// RTL runs only: the progress bounds the protocol asks to be recorded, the
// simulator's random seed, and the measured edges of every record in trace
// order, or none when the testbench reported no cycles.
struct RtlRun {
    std::uint64_t fairness_bound_cycles{};
    std::uint64_t watchdog_cycles{};
    std::uint64_t simulation_seed{};
    std::vector<RecordCycles> record_cycles{};
};

// Writes the success JSON (schema_version 1, measurement scope diagnostics_v4):
// effective configuration and integer counters only.
// No paths or memory contents; scripts/run_model.py adds input and build details
// under "provenance". RTL runs include the progress bounds and random seed.
// Takes a replay result, so the configuration is already validated. A model
// result with model-only counters has the warmup object after completed_records
// and a "model_only_counters" object after the counters. With rtl, backend is
// "rtl", an "rtl" object follows the counters, and neither model-only object is
// written. With record cycles, the rtl object
// ends with the latency_cycles, trace_cycles and driver_gap_cycles of
// docs/metrics.md.
void write_result_json(std::ostream&, const Config&, const ReplayResult&,
                       const RtlRun* rtl = nullptr);

} // namespace dgc
