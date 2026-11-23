#include "dgc/metrics.hpp"

namespace dgc {
namespace {

std::uint64_t& by_cause(CauseCounts& counts, Cause cause) {
    switch (cause) {
    case Cause::Coherence: return counts.coherence;
    case Cause::CacheReplacement: return counts.cache_replacement;
    case Cause::DirectoryReplacement: return counts.directory_replacement;
    case Cause::SplitReplacement: return counts.split_replacement;
    case Cause::Software: break; // Counted in V4Counters, not in the RTL's four causes.
    }
    throw ModelError("metrics: invalid event cause");
}

// The event kinds that are messages; the others are local outcomes or
// directory bookkeeping.
std::optional<Opcode> message_opcode(EventKind kind) {
    switch (kind) {
    case EventKind::GetS: return Opcode::GetS;
    case EventKind::GetM: return Opcode::GetM;
    case EventKind::Upgrade: return Opcode::Upgrade;
    case EventKind::PutS: return Opcode::PutS;
    case EventKind::PutM: return Opcode::PutM;
    case EventKind::GrantS: return Opcode::GrantS;
    case EventKind::GrantM: return Opcode::GrantM;
    case EventKind::ReleaseAck: return Opcode::ReleaseAck;
    case EventKind::ProbeS: return Opcode::ProbeS;
    case EventKind::ProbeI: return Opcode::ProbeI;
    case EventKind::ProbeData: return Opcode::ProbeData;
    case EventKind::ProbeDone: return Opcode::ProbeDone;
    case EventKind::FwdData: return Opcode::FwdData;
    case EventKind::Commit: return Opcode::Commit;
    case EventKind::CommitAck: return Opcode::CommitAck;
    case EventKind::MemRead: return Opcode::MemRead;
    case EventKind::MemWrite: return Opcode::MemWrite;
    case EventKind::MemData: return Opcode::MemData;
    case EventKind::MemAck: return Opcode::MemAck;
    default: return std::nullopt;
    }
}

Link link_of(Opcode opcode) {
    switch (opcode) {
    case Opcode::GetS: case Opcode::GetM: case Opcode::Upgrade: case Opcode::PutS: case Opcode::PutM:
    case Opcode::ProbeData: case Opcode::ProbeDone: case Opcode::Commit:
        return Link::CacheToDirectory;
    case Opcode::GrantS: case Opcode::GrantM: case Opcode::ReleaseAck: case Opcode::ProbeS:
    case Opcode::ProbeI: case Opcode::CommitAck:
        return Link::DirectoryToCache;
    case Opcode::FwdData: return Link::CacheToCache;
    case Opcode::MemRead: case Opcode::MemWrite: return Link::DirectoryToMemory;
    case Opcode::MemData: case Opcode::MemAck: return Link::MemoryToDirectory;
    }
    throw ModelError("metrics: invalid opcode");
}

bool carries_line(Opcode opcode, const Event& e) {
    switch (opcode) {
    case Opcode::PutM: case Opcode::GrantS: case Opcode::ProbeData: case Opcode::FwdData:
    case Opcode::MemWrite: case Opcode::MemData:
        return true;
    case Opcode::GrantM: return e.data_source != DataSource::None; // Without data, it answers an Upgrade.
    default: return false;
    }
}

void add(TrafficCounts& counts, std::uint64_t control_bytes, std::uint64_t payload_bytes) {
    ++counts.messages;
    counts.control_bytes += control_bytes;
    counts.payload_bytes += payload_bytes;
    counts.logical_bytes += control_bytes + payload_bytes;
}

std::uint64_t ceil_log2(std::uint64_t n) {
    std::uint64_t bits = 0;
    while ((std::uint64_t{1} << bits) < n) ++bits;
    return bits;
}

} // namespace

void CxlTraffic::observe(const StepResult& result, const Config& config) {
    for (const auto& event : result.events) {
        if (event.agent < config.cpu_agents) continue;
        const auto opcode = message_opcode(event.kind);
        if (!opcode || *opcode == Opcode::Commit || *opcode == Opcode::CommitAck) continue;
        const auto link = link_of(*opcode);
        if (link != Link::CacheToDirectory && link != Link::DirectoryToCache) continue;

        ++events_by_opcode[static_cast<std::size_t>(*opcode)][static_cast<std::size_t>(event.cause)];
        if (carries_line(*opcode, event)) {
            auto& bytes = link == Link::DirectoryToCache ? host_to_device_payload_bytes
                                                       : device_to_host_payload_bytes;
            bytes += config.line_bytes;
        }
    }
}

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

std::vector<std::pair<std::string, std::uint64_t>> v4_counter_values(const V4Counters& c) {
    std::vector<std::pair<std::string, std::uint64_t>> values{
        {"invalidated_lines.software", c.invalidated_lines_software},
        {"dirty_writeback_lines.software", c.dirty_writeback_lines_software},
        {"forwarded_lines", c.forwarded_lines},
        {"permission_only_grants", c.permission_only_grants},
        {"silent_evictions", c.silent_evictions},
        {"empty_probe_targets", c.empty_probe_targets}};
    const auto add_counts = [&](const std::string& path, const TrafficCounts& t) {
        values.emplace_back(path + ".messages", t.messages);
        values.emplace_back(path + ".control_bytes", t.control_bytes);
        values.emplace_back(path + ".payload_bytes", t.payload_bytes);
        values.emplace_back(path + ".logical_bytes", t.logical_bytes);
    };
    for (std::size_t op = 0; op < opcode_count; ++op)
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause)
            add_counts(std::string("traffic_by_opcode.") + opcode_names[op] + "." + traffic_cause_names[cause],
                       c.traffic_by_opcode[op][cause]);
    for (std::size_t link = 0; link < link_count; ++link)
        add_counts(std::string("traffic_by_link.") + link_names[link], c.traffic_by_link[link]);
    return values;
}

// The reference header: 5-bit opcode, 32-bit ID, source and destination of
// ceil(log2(A + 2)) bits each (A agents, the directory and memory), 32-bit
// address and 1-bit scope, rounded up to whole bytes.
Metrics::Metrics(const Config& config)
    : header_bytes_((5 + 32 + 2 * ceil_log2(config.agent_count + std::uint64_t{2}) + 32 + 1 + 7) / 8),
      line_bytes_(config.line_bytes) {}

void Metrics::reset() {
    counters_ = Counters{};
    v4_ = V4Counters{};
    line_entries_live_ = 0;
    region_entries_live_ = 0;
}

const Counters& Metrics::counters() const { return counters_; }
const V4Counters& Metrics::v4_counters() const { return v4_; }

void Metrics::observe(const StepResult& result) {
    auto& c = counters_;
    switch (result.op) {
    case Op::Read: ++c.read_ops; break;
    case Op::Write: ++c.write_ops; break;
    case Op::Handoff: ++c.handoff_ops; break;
    }
    // MemData/MemAck and ProbeData/PutM are responses or carriers of an already
    // counted memory access or dirty line, so they count only as traffic.
    for (const auto& e : result.events) {
        if (const auto opcode = message_opcode(e.kind)) {
            const auto payload_bytes = carries_line(*opcode, e) ? line_bytes_ : 0;
            add(v4_.traffic_by_opcode[static_cast<std::size_t>(*opcode)][static_cast<std::size_t>(e.cause)],
                header_bytes_, payload_bytes);
            add(v4_.traffic_by_link[static_cast<std::size_t>(link_of(*opcode))], header_bytes_, payload_bytes);
            if (*opcode == Opcode::GrantM && payload_bytes == 0) ++v4_.permission_only_grants;
        }
        switch (e.kind) {
        case EventKind::ReadHit: ++c.cache_read_hits; break;
        case EventKind::WriteHit: ++c.cache_write_hits; break;
        case EventKind::DataMiss: ++c.cache_data_misses; break;
        case EventKind::PermissionMiss: ++c.cache_permission_misses; break;
        case EventKind::GetS: case EventKind::GetM: case EventKind::Upgrade: ++c.directory_demand_lookups; break;
        case EventKind::PutS: case EventKind::PutM: ++c.directory_release_lookups; break;
        case EventKind::MemRead: ++c.memory_line_reads; break;
        case EventKind::MemWrite: ++c.memory_line_writes; break;
        case EventKind::Downgrade:
            ++c.downgraded_lines;
            if (e.cause == Cause::Coherence && e.line != e.target_line)
                ++c.collateral_downgraded_lines;
            break;
        case EventKind::Invalidate:
            if (e.cause == Cause::Software) ++v4_.invalidated_lines_software;
            else ++by_cause(c.invalidated_lines, e.cause);
            if (e.cause == Cause::Coherence && e.line != e.target_line)
                ++c.false_invalidated_lines;
            break;
        case EventKind::DirtyWriteback:
            if (e.cause == Cause::Software) ++v4_.dirty_writeback_lines_software;
            else ++by_cause(c.dirty_writeback_lines, e.cause);
            break;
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
        case EventKind::ProbeDone: if (e.empty_probe) ++v4_.empty_probe_targets; break;
        case EventKind::FwdData: ++v4_.forwarded_lines; break;
        case EventKind::SilentEviction: ++v4_.silent_evictions; break;
        case EventKind::Split: ++c.split_line_allocations; break;
        case EventKind::PresenceTransfer: ++c.split_owner_transfers; break;
        default: break;
        }
    }
}

} // namespace dgc
