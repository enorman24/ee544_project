#pragma once

#include "dgc/replay.hpp"

#include <ostream>

namespace dgc {

// Writes the raw success envelope (schema_version 1, measurement scope
// line_diagnostics_v1): effective configuration and integer counters only.
// No paths, provenance, timing, or memory contents; scripts/run_model.py adds
// provenance. Throws InputError for a configuration outside line mode.
void write_result_json(std::ostream&, const Config&, const ReplayResult&);

} // namespace dgc
