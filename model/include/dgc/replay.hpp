#pragma once

#include "dgc/metrics.hpp"

namespace dgc {

struct ReplayResult {
    Counters counters;
    std::uint64_t completed_records{};
    ModelSnapshot final_state; // Stable state at EOF; caches are not drained.
};

// Validates the configuration, supported mode and every record (including the
// sequence order) before executing anything, then runs a fresh core, byte
// scoreboard and counter collector. Returns only when all records complete and
// pass; InputError/ModelError otherwise, with no partial result.
ReplayResult replay(const Config&, const std::vector<TraceRecord>&);

} // namespace dgc
