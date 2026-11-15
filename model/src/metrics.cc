#include "dgc/metrics.hpp"

namespace dgc {
namespace {

std::uint64_t& by_cause(CauseCounts& counts, Cause cause) {
    switch (cause) {
    case Cause::Coherence: return counts.coherence;
    case Cause::CacheReplacement: return counts.cache_replacement;
    case Cause::DirectoryReplacement: return counts.directory_replacement;
    case Cause::SplitReplacement: return counts.split_replacement;
    }
    throw ModelError("metrics: invalid event cause");
}

} // namespace

std::vector<std::pair<std::string, std::uint64_t>> counter_values(const Counters& c) {
#define DGC_SCALAR_VALUE(name) {#name, c.name},
#define DGC_CAUSED_VALUE(name) {#name ".coherence", c.name.coherence}, \
    {#name ".cache_replacement", c.name.cache_replacement}, \
    {#name ".directory_replacement", c.name.directory_replacement}, \
    {#name ".split_replacement", c.name.split_replacement},
    return {DGC_COUNTER_FIELDS(DGC_SCALAR_VALUE, DGC_CAUSED_VALUE)};
#undef DGC_SCALAR_VALUE
#undef DGC_CAUSED_VALUE
}

void Metrics::reset() {
    counters_ = Counters{};
    line_entries_live_ = 0;
    region_entries_live_ = 0;
}

const Counters& Metrics::counters() const { return counters_; }

void Metrics::observe(const StepResult& result) {
    auto& c = counters_;
    switch (result.op) {
    case Op::Read: ++c.read_ops; break;
    case Op::Write: ++c.write_ops; break;
    case Op::Handoff: ++c.handoff_ops; break;
    }
    // MemData/MemAck and ProbeData/PutM are responses or carriers of an already
    // counted memory access or dirty line, so they have no counter here.
    for (const auto& e : result.events) {
        switch (e.kind) {
        case EventKind::ReadHit: ++c.cache_read_hits; break;
        case EventKind::WriteHit: ++c.cache_write_hits; break;
        case EventKind::DataMiss: ++c.cache_data_misses; break;
        case EventKind::PermissionMiss: ++c.cache_permission_misses; break;
        case EventKind::GetS: case EventKind::GetM: ++c.directory_demand_lookups; break;
        case EventKind::PutS: case EventKind::PutM: ++c.directory_release_lookups; break;
        case EventKind::MemRead: ++c.memory_line_reads; break;
        case EventKind::MemWrite: ++c.memory_line_writes; break;
        case EventKind::Downgrade:
            ++c.downgraded_lines;
            if (e.cause == Cause::Coherence && e.line != e.target_line)
                ++c.collateral_downgraded_lines;
            break;
        case EventKind::Invalidate:
            ++by_cause(c.invalidated_lines, e.cause);
            if (e.cause == Cause::Coherence && e.line != e.target_line)
                ++c.false_invalidated_lines;
            break;
        case EventKind::DirtyWriteback: ++by_cause(c.dirty_writeback_lines, e.cause); break;
        case EventKind::DirectoryAllocate: {
            const bool line = e.table == DirectoryTable::Line;
            auto& live = line ? line_entries_live_ : region_entries_live_;
            auto& peak = line ? c.peak_line_entries_live : c.peak_region_entries_live;
            if (++live > peak) peak = live;
            break;
        }
        case EventKind::DirectoryEvict:
            ++(e.table == DirectoryTable::Line ? c.line_directory_evictions
                                               : c.region_directory_evictions);
            [[fallthrough]];
        case EventKind::DirectoryFree: {
            auto& live = e.table == DirectoryTable::Line ? line_entries_live_ : region_entries_live_;
            if (live == 0) throw ModelError("metrics: freeing an empty directory");
            --live;
            break;
        }
        case EventKind::Split: ++c.split_line_allocations; break;
        case EventKind::PresenceTransfer: ++c.split_owner_transfers; break;
        default: break;
        }
    }
}

} // namespace dgc
