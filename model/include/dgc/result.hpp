#pragma once

#include "dgc/replay.hpp"

#include <ostream>

namespace dgc {

// RTL runs only: the progress bounds the protocol asks to be recorded, and the
// simulator's random seed.
struct RtlRun {
    std::uint64_t fairness_bound_cycles{};
    std::uint64_t watchdog_cycles{};
    std::uint64_t simulation_seed{};
};

// Writes the success JSON (schema_version 1, measurement scope diagnostics_v4):
// effective configuration and integer counters only.
// No paths or memory contents; scripts/run_model.py adds input and build details
// under "provenance". RTL runs include the progress bounds and random seed.
// Takes a replay result, so the configuration is already validated. A model
// result with model-only counters has a "model_only_counters" object after the
// counters. With rtl, backend is "rtl", an "rtl" object follows the counters,
// and model-only counters are never written.
void write_result_json(std::ostream&, const Config&, const ReplayResult&,
                       const RtlRun* rtl = nullptr);

} // namespace dgc
