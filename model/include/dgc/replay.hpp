#pragma once

#include "dgc/metrics.hpp"

namespace dgc {

struct ReplayResult {
    Counters counters;
    V4Counters v4_counters;
    std::uint64_t completed_records{};
    ModelSnapshot final_state; // Stable state at EOF; caches are not drained.
    // Set by replay(). Results built from an RTL run leave it absent, because
    // the RTL does not count these, so its result JSON omits them.
    std::optional<ModelOnlyCounters> model_only_counters{};
};

// Validates the configuration, supported mode and every record (including the
// sequence order) before executing anything, then runs a fresh core, byte
// scoreboard and counter collector. Returns only when all records complete and
// pass; InputError/ModelError otherwise, with no partial result.
// The scoreboard's full check (invariants plus all of memory) runs every
// full_check_every records and on the last one; the records in between check only
// the lines they touched. 1, the default, is the full check after every record.
ReplayResult replay(const Config&, const std::vector<TraceRecord>&, std::uint64_t full_check_every = 1);

} // namespace dgc
