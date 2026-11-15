#pragma once

#include "dgc/coherence_model.hpp"

#include <utility>

namespace dgc {

struct CauseCounts {
    std::uint64_t coherence{}, cache_replacement{}, directory_replacement{}, split_replacement{};
};

// One definition of the diagnostics_v3 fields, preserving JSON order. The two
// forms distinguish integers from the nested cause objects in result JSON.
#define DGC_COUNTER_FIELDS(SCALAR, CAUSED) \
    SCALAR(read_ops) \
    SCALAR(write_ops) \
    SCALAR(handoff_ops) \
    SCALAR(cache_read_hits) \
    SCALAR(cache_write_hits) \
    SCALAR(cache_data_misses) \
    SCALAR(cache_permission_misses) \
    SCALAR(directory_demand_lookups) \
    SCALAR(directory_release_lookups) \
    SCALAR(memory_line_reads) \
    SCALAR(memory_line_writes) \
    SCALAR(downgraded_lines) \
    CAUSED(invalidated_lines) \
    CAUSED(dirty_writeback_lines) \
    SCALAR(false_invalidated_lines) \
    SCALAR(collateral_downgraded_lines) \
    SCALAR(line_directory_evictions) \
    SCALAR(region_directory_evictions) \
    SCALAR(peak_line_entries_live) \
    SCALAR(peak_region_entries_live) \
    SCALAR(split_line_allocations) \
    SCALAR(split_owner_transfers)

// Each field has one increment source: an operation kind or logical event.
struct Counters {
#define DGC_SCALAR_FIELD(name) std::uint64_t name{};
#define DGC_CAUSED_FIELD(name) CauseCounts name;
    DGC_COUNTER_FIELDS(DGC_SCALAR_FIELD, DGC_CAUSED_FIELD)
#undef DGC_SCALAR_FIELD
#undef DGC_CAUSED_FIELD
};

#define DGC_SCALAR_SIZE(name) + 1
#define DGC_CAUSED_SIZE(name) + 4
constexpr std::size_t counter_count = 0 DGC_COUNTER_FIELDS(DGC_SCALAR_SIZE, DGC_CAUSED_SIZE);
#undef DGC_SCALAR_SIZE
#undef DGC_CAUSED_SIZE
// A field added outside the shared list must not escape DPI comparison.
static_assert(sizeof(Counters) == counter_count * sizeof(std::uint64_t),
              "add counters to DGC_COUNTER_FIELDS");

// Flat result-JSON paths, including each cause, for DPI and completeness tests.
std::vector<std::pair<std::string, std::uint64_t>> counter_values(const Counters&);

// Accumulates counters from completed steps; kept outside the protocol core.
class Metrics {
public:
    void reset();
    void observe(const StepResult&);
    const Counters& counters() const;

private:
    Counters counters_;
    std::uint64_t line_entries_live_{};
    std::uint64_t region_entries_live_{};
};

} // namespace dgc
