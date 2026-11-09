#include "dgc/metrics.hpp"

namespace dgc {
namespace {

std::uint64_t& by_cause(CauseCounts& counts, Cause cause) {
    switch (cause) {
    case Cause::Coherence: return counts.coherence;
    case Cause::CacheReplacement: return counts.cache_replacement;
    case Cause::DirectoryReplacement: return counts.directory_replacement;
    }
    throw ModelError("metrics: invalid event cause");
}

} // namespace

std::vector<std::pair<std::string, std::uint64_t>> counter_values(const Counters& c) {
#define DGC_SCALAR_VALUE(name) {#name, c.name},
#define DGC_CAUSED_VALUE(name) {#name ".coherence", c.name.coherence}, \
    {#name ".cache_replacement", c.name.cache_replacement}, \
    {#name ".directory_replacement", c.name.directory_replacement},
    return {DGC_COUNTER_FIELDS(DGC_SCALAR_VALUE, DGC_CAUSED_VALUE)};
#undef DGC_SCALAR_VALUE
#undef DGC_CAUSED_VALUE
}

void Metrics::reset() {
    counters_ = Counters{};
    entries_live_ = 0;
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
        case EventKind::DirectoryAllocate:
            ++entries_live_;
            if (entries_live_ > c.peak_entries_live) c.peak_entries_live = entries_live_;
            break;
        case EventKind::DirectoryEvict:
            ++c.directory_evictions;
            [[fallthrough]];
        case EventKind::DirectoryFree:
            if (entries_live_ == 0) throw ModelError("metrics: freeing an empty directory");
            --entries_live_;
            break;
        default: break;
        }
    }
}

} // namespace dgc
