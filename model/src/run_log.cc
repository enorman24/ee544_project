#include "dgc/run_log.hpp"

namespace dgc {
namespace {

// The count columns of a time-series row, in column order, as totals so far.
std::vector<std::uint64_t> count_columns(const Metrics& metrics) {
    const auto& c = metrics.counters();
    const auto& v4 = metrics.v4_counters();
    const auto& model_only = metrics.model_only_counters();
    const auto sum = [](const TableSearches& s) { return s.demand + s.release + s.internal; };
    std::uint64_t probes = 0, messages = 0, logical_bytes = 0;
    for (const auto opcode : {Opcode::ProbeS, Opcode::ProbeI})
        for (const auto& counts : v4.traffic_by_opcode[static_cast<std::size_t>(opcode)]) probes += counts.messages;
    for (const auto& counts : v4.traffic_by_link) {
        messages += counts.messages;
        logical_bytes += counts.logical_bytes;
    }
    return {c.read_ops, c.write_ops, c.handoff_ops, c.cache_data_misses, c.cache_permission_misses,
            c.directory_demand_lookups, c.directory_release_lookups, sum(model_only.directory_line_probes),
            sum(model_only.directory_region_probes), c.split_line_allocations, c.line_directory_evictions,
            c.region_directory_evictions, probes, messages, logical_bytes};
}

const char* state_name(DirectoryState state) {
    return state == DirectoryState::M ? "M" : state == DirectoryState::S ? "S" : "U";
}

// Whether two slots publish the same contents; every invalid slot is alike.
bool same(const DirectoryEntry& a, const DirectoryEntry& b) {
    if (!a.valid || !b.valid) return a.valid == b.valid;
    if (a.base != b.base || a.state != b.state || a.mask != b.mask || a.lines.size() != b.lines.size())
        return false;
    for (std::size_t i = 0; i < a.lines.size(); ++i)
        if (a.lines[i].mask != b.lines[i].mask || a.lines[i].m != b.lines[i].m) return false;
    return true;
}

bool same(const RegionEntry& a, const RegionEntry& b) {
    if (!a.valid || !b.valid) return a.valid == b.valid;
    return a.base == b.base && a.owner == b.owner && a.presence == b.presence && a.bypass == b.bypass;
}

// The exact decimal value of the bits, bit j weighing 2^j, for any region size.
std::string decimal(const std::vector<bool>& bits) {
    std::vector<unsigned> digits{0}; // Least significant first.
    for (auto j = bits.size(); j-- > 0;) {
        unsigned carry = bits[j];
        for (auto& digit : digits) {
            const auto doubled = digit * 2 + carry;
            digit = doubled % 10;
            carry = doubled / 10;
        }
        if (carry != 0) digits.push_back(carry);
    }
    std::string text;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) text += static_cast<char>('0' + *it);
    return text;
}

bool same_transaction(const std::optional<TransactionKey>& a, const std::optional<TransactionKey>& b) {
    return a && b && a->requester == b->requester && a->id == b->id;
}

} // namespace

TimeSeries::TimeSeries(std::ostream& out, const Config& config, std::uint64_t every)
    : out_(out), every_(every), metrics_(config), window_start_(count_columns(metrics_)) {
    out_ << "window,first_seq,last_seq,read_ops,write_ops,handoff_ops,cache_data_misses,"
            "cache_permission_misses,directory_demand_lookups,directory_release_lookups,"
            "directory_line_probes,directory_region_probes,split_line_allocations,"
            "line_directory_evictions,region_directory_evictions,probe_messages,messages,logical_bytes,"
            "line_entries_live,region_entries_live\n";
}

void TimeSeries::observe(const StepResult& step) {
    if (records_ == 0) first_seq_ = step.seq;
    metrics_.observe(step);
    last_seq_ = step.seq;
    if (++records_ == every_) write_window();
}

void TimeSeries::finish() {
    if (records_ != 0) write_window();
}

void TimeSeries::write_window() {
    const auto totals = count_columns(metrics_);
    out_ << window_ << ',' << first_seq_ << ',' << last_seq_;
    for (std::size_t i = 0; i < totals.size(); ++i) out_ << ',' << totals[i] - window_start_[i];
    out_ << ',' << metrics_.line_entries_live() << ',' << metrics_.region_entries_live() << '\n';
    window_start_ = totals;
    ++window_;
    records_ = 0;
}

EventLog::EventLog(std::ostream& out, const Config& config, const ModelSnapshot& initial)
    : out_(out), config_(config), directory_(initial.directory), regions_(initial.dual_regions) {}

std::string EventLog::line_entry_json(const DirectoryEntry& e) const {
    if (!e.valid) return "null";
    std::string text = std::string("{\"type\":\"") + (config_.mode == Mode::Region ? "region" : "line") +
                       "\",\"base\":" + std::to_string(e.base);
    if (sectored_region(config_)) {
        text += ",\"lines\":[";
        for (std::size_t i = 0; i < e.lines.size(); ++i)
            text += std::string(i ? "," : "") + "{\"mask\":" + std::to_string(e.lines[i].mask) +
                    ",\"m\":" + (e.lines[i].m ? "true" : "false") + "}";
        return text + "]}";
    }
    return text + ",\"state\":\"" + state_name(e.state) + "\",\"mask\":" + std::to_string(e.mask) + "}";
}

std::string EventLog::region_entry_json(const RegionEntry& e) const {
    if (!e.valid) return "null";
    const char* bypass = e.bypass == BypassState::Granted ? "granted"
                       : e.bypass == BypassState::Revoked ? "revoked" : "none";
    return "{\"type\":\"region\",\"base\":" + std::to_string(e.base) + ",\"owner\":" + std::to_string(e.owner) +
           ",\"presence\":" + decimal(e.presence) + ",\"bypass\":\"" + bypass + "\"}";
}

void EventLog::write(const TraceRecord& record, const StepResult& step, const ModelSnapshot& after,
                     const char* miss_cause) {
    const char* op = record.op == Op::Read ? "READ" : record.op == Op::Write ? "WRITE" : "HANDOFF";
    const char* outcome = "none";
    if (record.op != Op::Handoff) {
        const auto first = step.events.front().kind;
        outcome = first == EventKind::DataMiss ? "data_miss"
                : first == EventKind::PermissionMiss ? "permission_miss"
                : first == EventKind::Uncached ? "uncached" : "hit";
    }
    std::string line = "{\"seq\":" + std::to_string(record.seq) + ",\"agent\":" + std::to_string(record.agent) +
                       ",\"op\":\"" + op + "\",\"address\":" + std::to_string(record.address) +
                       ",\"outcome\":\"" + outcome + "\",\"miss_cause\":" +
                       (miss_cause ? std::string("\"") + miss_cause + "\"" : std::string("null")) +
                       ",\"messages\":[";

    // The bookkeeping events name the transactions whose messages carry the
    // grant and revoke bits, and the bypass fill whose memory read skips the
    // directory.
    std::optional<TransactionKey> grant, revoke, bypass_fill;
    std::uint32_t revoked_owner = 0;
    for (const auto& e : step.events) {
        if (e.kind == EventKind::BypassGrant) grant = e.transaction;
        if (e.kind == EventKind::BypassFill) bypass_fill = e.transaction;
        if (e.kind == EventKind::BypassRevoke && e.cause == Cause::Coherence) {
            revoke = e.transaction;
            revoked_owner = e.agent;
        }
    }
    const auto directory = config_.agent_count;
    const auto memory = config_.agent_count + 1;
    bool first_message = true;
    bool region_probe = false; // The scope of the probe the next ProbeDone answers.
    for (const auto& e : step.events) {
        const auto opcode = message_opcode(e.kind);
        if (!opcode) continue;
        // A software line (every line in software mode, or a software-range
        // line) has no directory, so its messages, which all have cause
        // software, go between the agent and memory; a bypass fill and a region
        // fill line read memory directly too.
        const bool direct = e.cause == Cause::Software || same_transaction(e.transaction, bypass_fill) ||
                            e.cause == Cause::Prefetch;
        std::uint32_t source = e.agent, destination = directory;
        std::vector<const char*> flags;
        switch (*opcode) {
        case Opcode::GrantS: case Opcode::GrantM: case Opcode::ReleaseAck: case Opcode::CommitAck:
        case Opcode::DataNC: case Opcode::AckNC:
            source = directory;
            destination = e.agent;
            if (*opcode == Opcode::GrantM && same_transaction(e.transaction, grant)) flags.push_back("grant");
            if (!e.region_mask.empty()) flags.push_back("exclusion_mask");
            break;
        case Opcode::Commit:
            if (!e.region_mask.empty()) flags.push_back("fill_mask");
            break;
        case Opcode::ProbeS: case Opcode::ProbeI:
            source = directory;
            destination = e.agent;
            // A sectored entry's demand probes cover the target line alone.
            region_probe = e.sweep || (config_.mode == Mode::Region &&
                                       !(sectored_region(config_) && e.cause == Cause::Coherence));
            if (!e.sweep && e.cause == Cause::Coherence && e.agent == revoked_owner &&
                same_transaction(e.transaction, revoke))
                flags.push_back("revoke");
            if (e.sweep) flags.push_back("sweep");
            break;
        case Opcode::ProbeDone:
            if (e.forwarded) flags.push_back("forwarded");
            if (e.empty_probe) flags.push_back("empty");
            if (e.held_mask) flags.push_back("held_mask");
            if (e.held) flags.push_back("held");
            break;
        case Opcode::GetM:
            if (e.held) flags.push_back("held");
            break;
        case Opcode::FwdData:
            destination = e.transaction->requester;
            // A forward answers a GetM dirty and a GetS clean.
            if (record.op == Op::Write) flags.push_back("dirty");
            break;
        case Opcode::PutS: case Opcode::PutM:
            if (e.last_line) flags.push_back("last_line");
            break;
        case Opcode::MemRead: case Opcode::MemWrite:
            source = direct ? e.agent : directory;
            destination = memory;
            break;
        case Opcode::MemData: case Opcode::MemAck:
            source = memory;
            destination = direct ? e.agent : directory;
            break;
        default: break; // GetS, Upgrade, ProbeData, ReadNC and WriteNC go from the agent to the directory, as Commit does.
        }
        const bool region_scope = (*opcode == Opcode::ProbeS || *opcode == Opcode::ProbeI ||
                                   *opcode == Opcode::ProbeDone) && region_probe;
        // A WriteNC's address field holds the write's byte address.
        const auto address = *opcode == Opcode::WriteNC ? record.address : e.line;
        line += std::string(first_message ? "" : ",") + "{\"opcode\":\"" +
                opcode_names[static_cast<std::size_t>(*opcode)] + "\",\"source\":" + std::to_string(source) +
                ",\"destination\":" + std::to_string(destination) + ",\"address\":" + std::to_string(address) +
                ",\"scope\":\"" + (region_scope ? "region" : "line") + "\",\"cause\":\"" +
                traffic_cause_names[static_cast<std::size_t>(e.cause)] + "\",\"payload_bytes\":" +
                std::to_string(payload_bytes(*opcode, e, config_.line_bytes)) + ",\"transaction\":" +
                (e.transaction ? "[" + std::to_string(e.transaction->requester) + "," +
                                     std::to_string(e.transaction->id) + "]"
                               : std::string("null")) +
                ",\"flags\":[";
        for (std::size_t i = 0; i < flags.size(); ++i) line += std::string(i ? "," : "") + "\"" + flags[i] + "\"";
        line += "]}";
        first_message = false;
    }

    // In the pool, one slot holds a line entry, a region entry or neither.
    line += "],\"entries\":[";
    bool first_entry = true;
    const auto add_entry = [&](const char* table, std::size_t slot, const std::string& entry) {
        line += std::string(first_entry ? "" : ",") + "{\"table\":\"" + table + "\",\"slot\":" +
                std::to_string(slot) + ",\"entry\":" + entry + "}";
        first_entry = false;
    };
    const bool pool = dual_pool(config_);
    const char* first_table = pool ? "pool" : config_.mode == Mode::Region ? "region" : "line";
    for (std::size_t slot = 0; slot < directory_.size(); ++slot) {
        const bool line_changed = !same(directory_[slot], after.directory[slot]);
        const bool region_changed = pool && !same(regions_[slot], after.dual_regions[slot]);
        if (!line_changed && !region_changed) continue;
        add_entry(first_table, slot, !pool || after.directory[slot].valid ? line_entry_json(after.directory[slot])
                                                                        : region_entry_json(after.dual_regions[slot]));
        directory_[slot] = after.directory[slot];
        if (pool) regions_[slot] = after.dual_regions[slot];
    }
    if (!pool)
        for (std::size_t slot = 0; slot < regions_.size(); ++slot) {
            if (same(regions_[slot], after.dual_regions[slot])) continue;
            add_entry("region", slot, region_entry_json(after.dual_regions[slot]));
            regions_[slot] = after.dual_regions[slot];
        }
    out_ << line << "]}\n";
}

} // namespace dgc
