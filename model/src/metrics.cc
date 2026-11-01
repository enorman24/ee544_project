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

void Metrics::reset() { counters_ = Counters{}; }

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
        case EventKind::Downgrade: ++c.downgraded_lines; break;
        case EventKind::Invalidate: ++by_cause(c.invalidated_lines, e.cause); break;
        case EventKind::DirtyWriteback: ++by_cause(c.dirty_writeback_lines, e.cause); break;
        default: break;
        }
    }
}

} // namespace dgc
