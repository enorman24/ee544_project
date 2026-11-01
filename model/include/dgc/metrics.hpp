#pragma once

#include "dgc/line_model.hpp"

namespace dgc {

struct CauseCounts {
    std::uint64_t coherence{}, cache_replacement{}, directory_replacement{};
};

// Line diagnostic subset of docs/metrics.md (measurement scope
// line_diagnostics_v1). Each field has exactly one increment source: the
// completed operation kind or one logical event kind. Unimplemented metrics
// are absent rather than reported as zero.
struct Counters {
    std::uint64_t read_ops{}, write_ops{}, handoff_ops{};
    std::uint64_t cache_read_hits{}, cache_write_hits{};
    std::uint64_t cache_data_misses{}, cache_permission_misses{};
    std::uint64_t directory_demand_lookups{}, directory_release_lookups{};
    std::uint64_t memory_line_reads{}, memory_line_writes{};
    std::uint64_t downgraded_lines{};
    CauseCounts invalidated_lines, dirty_writeback_lines;
};

// Accumulates counters from completed steps; kept outside the protocol core.
class Metrics {
public:
    void reset();
    void observe(const StepResult&);
    const Counters& counters() const;

private:
    Counters counters_;
};

} // namespace dgc
