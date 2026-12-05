#pragma once

#include "dgc/metrics.hpp"

#include <ostream>

namespace dgc {

// The warm-up window's records and operations (docs/metrics.md, Warm-up); all 0 without one.
struct WarmupCounts {
    std::uint64_t records{}, read_ops{}, write_ops{}, handoff_ops{};
};

struct ReplayResult {
    Counters counters;
    V4Counters v4_counters;
    std::uint64_t completed_records{};
    ModelSnapshot final_state; // Stable state at EOF; caches are not drained.
    // Set by replay(). Results built from an RTL run leave it absent, because
    // the RTL does not count these, so its result JSON omits them.
    std::optional<ModelOnlyCounters> model_only_counters{};
    WarmupCounts warmup{}; // Model results only.
    std::optional<CxlTraffic> cxl_traffic{}; // Only with ReplayOptions::cxl_traffic.
};

// A model run's choices outside the configuration (docs/metrics.md, Warm-up and
// Time series and event log). None changes what the model does.
struct ReplayOptions {
    // Records seq < warmup_records are replayed and checked but not counted.
    std::uint64_t warmup_records{};
    // With timeseries_every N > 0, one CSV row per N records goes to timeseries.
    std::uint64_t timeseries_every{};
    std::ostream* timeseries{};
    std::ostream* event_log{}; // One JSON line per record, if set.
    bool cxl_traffic{};        // Count the modeled CXL.cache link traffic.
    CxlHome cxl_home{};        // Its placement; Device only with cxl_traffic.
};

// The longest trace the event log accepts.
constexpr std::size_t event_log_record_limit = 50000;

// InputError if the warm-up is not below the record count or the event log is
// asked for a longer trace than it accepts or with mode switching; replay()
// checks this too.
void check_replay_options(const Config&, std::uint64_t warmup_records, bool event_log, std::size_t records);

// Validates the configuration, supported mode, every record (including the
// sequence order) and the options before executing anything, then runs a fresh
// core, byte scoreboard and counter collector. Returns only when all records
// complete and pass; InputError/ModelError otherwise, with no partial result
// (the time series and event log may be partly written).
// The scoreboard's full check (invariants plus all of memory) runs every
// full_check_every records and on the last one; the records in between check only
// the lines they touched. 1, the default, is the full check after every record.
// policies are the trace's declarations (parse_trace), validated here too.
ReplayResult replay(const Config&, const std::vector<TraceRecord>&, std::uint64_t full_check_every = 1,
                    const ReplayOptions& options = {}, const std::vector<PolicyDeclaration>& policies = {});

} // namespace dgc
