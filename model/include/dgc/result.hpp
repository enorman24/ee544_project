#pragma once

#include "dgc/replay.hpp"

#include <ostream>

namespace dgc {

// RTL runs only (decision 0003): the progress bounds the protocol asks to be
// recorded, and the simulator's random seed.
struct RtlRun {
    std::uint64_t fairness_bound_cycles{};
    std::uint64_t watchdog_cycles{};
    std::uint64_t simulation_seed{};
};

// Writes the raw success envelope (schema_version 1, measurement scope
// line_diagnostics_v1): effective configuration and integer counters only.
// No paths, provenance, timing, or memory contents; scripts/run_model.py adds
// provenance. Throws InputError for a configuration outside line mode.
// With rtl, backend is "rtl" and an "rtl" object follows the counters.
void write_result_json(std::ostream&, const Config&, const ReplayResult&,
                       const RtlRun* rtl = nullptr);

} // namespace dgc
