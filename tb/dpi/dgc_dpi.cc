// DPI-C adapter: see dgc_dpi.hpp for the lifecycle and comparison rules.
#include "dgc_dpi.hpp"

#include "dgc/result.hpp"
#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace {

using namespace dgc;

// A caller error or an RTL/model mismatch; the message is reported as is.
class Failure : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

std::string hex(std::uint64_t value) {
    std::ostringstream text;
    text << "0x" << std::hex << value;
    return text.str();
}

const char* cache_state(unsigned s) { return s == 0 ? "I" : s == 1 ? "S" : "M"; }
const char* dir_state(unsigned s) { return s == 0 ? "U" : s == 1 ? "S" : "M"; }
const char* bypass_state(unsigned s) { return s == 0 ? "none" : s == 1 ? "granted" : "revoked"; }

template<class Parse> auto parse_file(const std::string& path, Parse parse) {
    std::ifstream input(path, std::ios::binary); // The parsers handle LF/CRLF themselves.
    if (!input.is_open()) throw InputError(path + ": cannot open");
    try {
        return parse(input);
    } catch (const InputError& e) {
        throw InputError(path + ": " + e.what());
    }
}

struct SlotReport {
    unsigned state{};
    unsigned dirty{};
    std::uint64_t line{};
    Bytes data;
};

struct EntryReport {
    unsigned valid{};
    std::uint64_t line{};
    unsigned state{};
    unsigned mask{};
};

struct RegionReport {
    unsigned valid{};
    std::uint64_t base{};
    unsigned owner{};
    unsigned bypass{};
    std::vector<std::optional<std::uint32_t>> presence; // 32 lines per word.
};

struct TagReport {
    unsigned valid{};
    std::uint64_t base{};
    unsigned m{};
};

struct ProbeReport {
    unsigned agent{};
    std::uint64_t line{};
    bool invalidate{};
    unsigned scope{};
    // Compare scope separately so its diagnostic names the wrong granularity.
    bool operator==(const ProbeReport& o) const {
        return agent == o.agent && line == o.line && invalidate == o.invalidate;
    }
};

struct ForwardReport {
    unsigned holder{};
    unsigned requester{};
    std::uint64_t line{};
    bool dirty{};
    bool operator==(const ForwardReport& o) const {
        return holder == o.holder && requester == o.requester && line == o.line && dirty == o.dirty;
    }
};

// One set's replacement words, as dgc_cache_replacement documents them.
using SetReport = std::vector<std::optional<std::uint32_t>>;

// Whether a traffic_by_opcode path is one the RTL never sends, so it is 0
// without a report: the region fill's cause, and the untracked accelerators'
// ReadNC to AckNC (the RTL subset rejects both options).
bool model_only_traffic(const std::string& path) {
    if (path.find(std::string(".") + traffic_cause_names[static_cast<std::size_t>(Cause::Prefetch)] + ".") !=
        std::string::npos)
        return true;
    for (auto op = static_cast<std::size_t>(Opcode::ReadNC); op < opcode_count; ++op)
        if (path.find(std::string(".") + opcode_names[op] + ".") != std::string::npos) return true;
    return false;
}

// The counters the RTL reports, by result-JSON name: the diagnostics_v3 set, the
// diagnostics_v4 scalars, and each traffic_by_opcode entry's message count but
// the model-only ones. The byte counts and traffic_by_link follow from those
// (with_traffic_bytes).
const std::set<std::string>& reported_counters() {
    static const auto names = [] {
        std::set<std::string> found;
        for (const auto& c : counter_values(Counters{})) found.insert(c.first);
        const std::string opcode = "traffic_by_opcode.", messages = ".messages";
        for (const auto& c : v4_counter_values(V4Counters{})) {
            const auto& name = c.first;
            const bool message_count = name.compare(0, opcode.size(), opcode) == 0 &&
                name.size() > messages.size() &&
                name.compare(name.size() - messages.size(), messages.size(), messages) == 0 &&
                !model_only_traffic(name);
            if (message_count || name.compare(0, 8, "traffic_") != 0) found.insert(name);
        }
        return found;
    }();
    return names;
}

// Each opcode's link class and whether it carries a line, in Opcode order, as
// docs/metrics.md (Traffic) defines them. A GrantM carries data except the one
// that answers an Upgrade, which with_traffic_bytes subtracts. The derived
// counts are compared with the model's every record, so this table cannot
// drift from Metrics unnoticed.
struct OpcodeTraffic {
    Link link;
    bool data;
};
constexpr std::array<OpcodeTraffic, opcode_count> opcode_traffic{{
    {Link::CacheToDirectory, false},  // GetS
    {Link::CacheToDirectory, false},  // GetM
    {Link::CacheToDirectory, false},  // Upgrade
    {Link::CacheToDirectory, false},  // PutS
    {Link::CacheToDirectory, true},   // PutM
    {Link::DirectoryToCache, true},   // GrantS
    {Link::DirectoryToCache, true},   // GrantM
    {Link::DirectoryToCache, false},  // ReleaseAck
    {Link::DirectoryToCache, false},  // ProbeS
    {Link::DirectoryToCache, false},  // ProbeI
    {Link::CacheToDirectory, true},   // ProbeData
    {Link::CacheToDirectory, false},  // ProbeDone
    {Link::CacheToCache, true},       // FwdData
    {Link::CacheToDirectory, false},  // Commit
    {Link::DirectoryToCache, false},  // CommitAck
    {Link::DirectoryToMemory, false}, // MemRead
    {Link::DirectoryToMemory, true},  // MemWrite
    {Link::MemoryToDirectory, true},  // MemData
    {Link::MemoryToDirectory, false}, // MemAck
    {Link::CacheToDirectory, false},  // ReadNC
    {Link::CacheToDirectory, false},  // WriteNC: its payload is the record's size, and the RTL never sends one
    {Link::DirectoryToCache, true},   // DataNC
    {Link::DirectoryToCache, false},  // AckNC
}};

// The reference header of docs/metrics.md: 5-bit opcode, 32-bit ID, source and
// destination of ceil(log2(A + 2)) bits each, 32-bit address and 1-bit scope,
// plus extra_bits, rounded up to whole bytes.
std::uint64_t header_bytes(const Config& config, std::uint64_t extra_bits = 0) {
    std::uint64_t endpoint_bits = 0;
    while ((std::uint64_t{1} << endpoint_bits) < config.agent_count + std::uint64_t{2}) ++endpoint_bits;
    return (5 + 32 + 2 * endpoint_bits + 32 + 1 + extra_bits + 7) / 8;
}

// Messages per cause, cumulative, in the result's cause order: the owner
// bypass's sweeps, or the resync's held-mask ProbeDones.
using CauseCounts = std::array<std::uint64_t, traffic_cause_count>;

// The reported counters plus the byte counts and link totals derived from the
// message counts. Every Upgrade is coherence, so each permission-only grant is
// a GrantM.coherence message without a line. A sweep's header also carries its
// R-bit mask, and so does the header of the ProbeDone that answers a revoke
// probe under the resync (its held mask); the RTL counts neither, so they come
// from the model's matched events, and the rest of that cause's ProbeIs or
// ProbeDones have the plain header. at prefixes an error.
std::map<std::string, std::uint64_t> with_traffic_bytes(const Config& config,
                                                        std::map<std::string, std::uint64_t> counts,
                                                        const CauseCounts& sweeps, const CauseCounts& held_masks,
                                                        const std::string& at) {
    const auto header = header_bytes(config);
    const auto mask_header = header_bytes(config, config.region_lines);
    const auto permission_only = counts.at("permission_only_grants");
    const auto grant_m = std::string("traffic_by_opcode.GrantM.coherence");
    const auto grant_m_messages = counts.at(grant_m + ".messages");
    if (permission_only > grant_m_messages)
        throw Failure(at + "counter permission_only_grants " + std::to_string(permission_only) + " exceeds " +
                      grant_m + ".messages " + std::to_string(grant_m_messages));
    std::array<TrafficCounts, link_count> links{};
    for (std::size_t op = 0; op < opcode_count; ++op)
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause) {
            const auto path = std::string("traffic_by_opcode.") + opcode_names[op] + "." + traffic_cause_names[cause];
            if (static_cast<Cause>(cause) == Cause::Prefetch || op >= static_cast<std::size_t>(Opcode::ReadNC))
                counts[path + ".messages"] = 0; // model_only_traffic: never reported.
            const auto messages = counts.at(path + ".messages");
            const auto with_line = path == grant_m ? messages - permission_only : messages;
            const auto payload = opcode_traffic[op].data ? with_line * config.line_bytes : 0;
            const bool probe_i = static_cast<Opcode>(op) == Opcode::ProbeI;
            const auto masked = probe_i ? sweeps[cause]
                              : static_cast<Opcode>(op) == Opcode::ProbeDone ? held_masks[cause] : 0;
            if (masked > messages)
                throw Failure(at + "counter " + path + ".messages " + std::to_string(messages) +
                              " is below the model's " + std::to_string(masked) +
                              (probe_i ? " sweeps" : " held masks"));
            const auto control = (messages - masked) * header + masked * mask_header;
            counts[path + ".control_bytes"] = control;
            counts[path + ".payload_bytes"] = payload;
            counts[path + ".logical_bytes"] = control + payload;
            auto& link = links[static_cast<std::size_t>(opcode_traffic[op].link)];
            link.messages += messages;
            link.control_bytes += control;
            link.payload_bytes += payload;
            link.logical_bytes += control + payload;
        }
    for (std::size_t l = 0; l < link_count; ++l) {
        const auto path = std::string("traffic_by_link.") + link_names[l];
        counts[path + ".messages"] = links[l].messages;
        counts[path + ".control_bytes"] = links[l].control_bytes;
        counts[path + ".payload_bytes"] = links[l].payload_bytes;
        counts[path + ".logical_bytes"] = links[l].logical_bytes;
    }
    return counts;
}

std::string describe(const std::vector<ProbeReport>& probes, std::size_t k) {
    if (k >= probes.size()) return "none";
    const auto& p = probes[k];
    return std::string(p.invalidate ? "ProbeI" : "ProbeS") + " cache " + std::to_string(p.agent) + " line " +
           hex(p.line);
}

std::string describe(const std::vector<ForwardReport>& forwards, std::size_t k) {
    if (k >= forwards.size()) return "none";
    const auto& f = forwards[k];
    return "cache " + std::to_string(f.holder) + " to cache " + std::to_string(f.requester) + " line " +
           hex(f.line) + (f.dirty ? " dirty" : " clean");
}

struct Run {
    Config config;
    std::vector<TraceRecord> records;
    CoherenceModel model;
    ByteScoreboard board;
    Metrics metrics;
    std::size_t next{}; // Index of the record dgc_complete expects.
    bool finished{};
    // The model's sweeps and held-mask ProbeDones through record `next`, for the byte rule.
    CauseCounts sweeps{};
    CauseCounts held_masks{};

    // Reports for record `next`, cleared when it completes.
    std::vector<std::vector<std::optional<SlotReport>>> slots;
    std::vector<std::vector<SetReport>> cache_sets; // Per agent, per set.
    std::vector<std::optional<EntryReport>> entries;
    std::vector<SetReport> dir_sets;
    std::vector<std::optional<RegionReport>> regions; // Dual mode only; empty otherwise.
    std::vector<SetReport> region_sets; // Dual mode only; empty otherwise.
    // Per agent, with the owner bypass or the region buffer only; empty otherwise.
    std::vector<std::vector<std::optional<TagReport>>> tags;
    std::vector<std::vector<SetReport>> tag_sets;
    // With the recently-split filter only; empty otherwise.
    std::vector<std::optional<std::uint32_t>> split_filter_words;
    std::optional<std::uint64_t> split_filter_count;
    // With the non-inclusive filter only, one per counter; empty otherwise.
    std::vector<std::optional<std::uint32_t>> hidden_counters;
    std::vector<std::pair<std::uint64_t, Bytes>> mem_writes;
    std::vector<ProbeReport> probes; // In acceptance order.
    std::vector<ForwardReport> forwards; // In acceptance order.
    std::map<std::string, std::uint64_t> counters; // Cumulative through record `next`.
    std::optional<std::pair<std::uint64_t, std::uint64_t>> edges; // Record `next`'s issue, completion.

    // Issue and completion edges of every completed record, or none for a run
    // that never reports them.
    std::vector<RecordCycles> record_cycles;

    Run(const Config& c, std::vector<TraceRecord> r)
        : config(c), records(std::move(r)), model(config), board(config), metrics(config) { clear_reports(); }

    // Dual mode's directory table is its line table; its region table is
    // separate. With the shared pool both are the pool's P slots, and the pool's
    // one replacement state per set is reported as the directory table's.
    std::uint64_t directory_ways() const {
        return config.mode == Mode::Region ? config.directory_region_ways
             : dual_pool(config) ? config.dual_pool_ways : config.directory_line_ways;
    }
    std::uint64_t directory_entries() const {
        return config.mode == Mode::Region ? config.directory_region_entries
             : dual_pool(config) ? config.dual_pool_entries : config.directory_line_entries;
    }
    std::uint64_t region_entries() const {
        return config.mode != Mode::Dual ? 0 : dual_pool(config) ? config.dual_pool_entries
                                                                  : config.directory_region_entries;
    }

    // Empty reports for each set of a table of `slots` slots and `ways` ways.
    std::vector<SetReport> set_reports(std::uint64_t slots, std::uint64_t ways) const {
        const auto words = config.replacement == Replacement::RoundRobin ? 1 : (ways + 31) / 32;
        return std::vector<SetReport>(slots / ways, SetReport(words));
    }

    void clear_reports() {
        slots.clear();
        cache_sets.clear();
        for (std::uint32_t a = 0; a < config.agent_count; ++a) {
            slots.emplace_back(cache_lines(config, a));
            cache_sets.push_back(set_reports(cache_lines(config, a), config.cache_ways));
        }
        entries.assign(directory_entries(), std::nullopt);
        dir_sets = set_reports(entries.size(), directory_ways());
        regions.assign(region_entries(), std::nullopt);
        region_sets = set_reports(dual_pool(config) ? 0 : regions.size(), config.directory_region_ways);
        tags.clear();
        tag_sets.clear();
        if (owner_bypass(config) || region_buffer(config))
            for (std::uint32_t a = 0; a < config.agent_count; ++a) {
                tags.emplace_back(config.owner_bypass_entries);
                tag_sets.push_back(set_reports(config.owner_bypass_entries, config.owner_bypass_ways));
            }
        split_filter_words.assign(split_filter(config) ? (config.split_filter_bits + 31) / 32 : 0, std::nullopt);
        split_filter_count.reset();
        hidden_counters.assign(non_inclusive(config) ? config.hidden_filter_buckets : 0, std::nullopt);
        mem_writes.clear();
        probes.clear();
        forwards.clear();
        counters.clear();
        edges.reset();
    }

    Bytes line_bytes(const dgc_word_t* data, unsigned nbytes) const {
        if (nbytes != config.line_bytes)
            throw Failure("nbytes " + std::to_string(nbytes) + " is not line_bytes " +
                          std::to_string(config.line_bytes));
        if (!data) throw Failure("null data");
        Bytes bytes(nbytes);
        for (unsigned i = 0; i < nbytes; ++i)
            bytes[i] = static_cast<std::uint8_t>(data[i / 4] >> (8 * (i % 4)));
        return bytes;
    }

    // Reports belong to record `next`, which must still exist.
    void require_pending() const {
        if (finished) throw Failure("run already finished");
        if (next == records.size()) throw Failure("all records are already complete");
    }
};

std::unique_ptr<Run> run;
std::string last_error;
bool failed = false;

Run& current() {
    if (!run) throw Failure("no open run; call dgc_open first");
    if (run->finished) throw Failure("run already finished");
    return *run;
}

// Runs body with the sticky-failure rule; no exception crosses into C.
template<class Body> int guarded(const char* function, Body body) {
    if (failed) return 1;
    try {
        body();
        return 0;
    } catch (const std::exception& e) {
        last_error = std::string(function) + ": " + e.what();
    } catch (...) {
        last_error = std::string(function) + ": unknown exception";
    }
    failed = true;
    return 1;
}

std::string first_byte_difference(const Bytes& rtl, const Bytes& model) {
    for (std::size_t i = 0; i < model.size(); ++i)
        if (rtl[i] != model[i])
            return "byte " + std::to_string(i) + ": rtl " + hex(rtl[i]) + " model " + hex(model[i]);
    return {};
}

// Records one replacement word of set `set` of a table (`table` names it in
// messages). Tree bits at or above node ways - 1 must be 0.
void report_replacement(Run& r, std::vector<SetReport>& sets, std::uint64_t ways, const std::string& table,
                        unsigned set, unsigned word, unsigned bits) {
    r.require_pending();
    const auto where = table + " set " + std::to_string(set);
    if (set >= sets.size()) throw Failure(where + " out of range");
    auto& words = sets[set];
    const auto at = where + " replacement word " + std::to_string(word);
    if (word >= words.size()) throw Failure(at + " out of range");
    if (r.config.replacement == Replacement::TreePlru) {
        const auto nodes = ways - 1;
        // Node bits that fall in this word; any bit above them must be 0.
        const auto used = nodes > 32 * std::uint64_t{word} ? nodes - 32 * std::uint64_t{word} : 0;
        if (used < 32 && (bits >> used) != 0)
            throw Failure(at + ": bits " + hex(bits) + " set at or above tree node " + std::to_string(nodes));
    }
    if (words[word]) throw Failure(at + " reported twice for seq " + std::to_string(r.next));
    words[word] = bits;
}

void require_reported(const std::vector<SetReport>& sets, const std::string& table, const std::string& at) {
    for (std::size_t s = 0; s < sets.size(); ++s)
        for (std::size_t w = 0; w < sets[s].size(); ++w)
            if (!sets[s][w])
                throw Failure(at + table + " set " + std::to_string(s) + " replacement word " + std::to_string(w) +
                              " not reported");
}

// The round_robin pointer, or each tree node, of every set.
void compare_replacement(const Run& r, const std::vector<SetReport>& sets, const ReplacementState& model,
                         std::uint64_t ways, const std::string& where) {
    for (std::size_t s = 0; s < sets.size(); ++s) {
        const auto set = where + "set " + std::to_string(s) + " ";
        if (r.config.replacement == Replacement::RoundRobin) {
            if (*sets[s][0] != model.next_way[s])
                throw Failure(set + "pointer: rtl " + std::to_string(*sets[s][0]) + " model " +
                              std::to_string(model.next_way[s]));
            continue;
        }
        const auto nodes = static_cast<std::size_t>(ways - 1);
        for (std::size_t n = 0; n < nodes; ++n) {
            const bool rtl = (*sets[s][n / 32] >> (n % 32)) & 1u;
            const bool expected = model.tree[s * nodes + n];
            if (rtl != expected)
                throw Failure(set + "tree node " + std::to_string(n) + ": rtl " + std::to_string(rtl) + " model " +
                              std::to_string(expected));
        }
    }
}

void compare(Run& r, const TraceRecord& record, const StepResult& step, const ModelSnapshot& snap) {
    const std::string at = "seq " + std::to_string(record.seq) + " ";
    const auto& c = r.config;

    // Probes first: a missing or extra probe is the cause of any state
    // difference it leaves. Compared in order, because the protocol fixes it
    // (a replaced entry's holders, then the demand's targets, each in agent-ID
    // order). A probe to a cache without the line changes no state, so only
    // this check sees it.
    // The model's probe event has no scope. Region mode probes regions, except
    // that a sectored entry's demand probes (cause coherence) cover the target
    // line alone; only its replacement probes cover the region. A dual mode
    // sweep covers its region. The event has no mask: SweepMask_A checks it,
    // and a wrong bit for a line the owner holds is also a state difference.
    std::vector<ProbeReport> model_probes;
    for (const auto& e : step.events)
        if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI) {
            const bool region_scope =
                (c.mode == Mode::Region && !(sectored_region(c) && e.cause == Cause::Coherence)) || e.sweep;
            model_probes.push_back({e.agent, e.line, e.kind == EventKind::ProbeI, region_scope ? 1u : 0u});
        }
    for (std::size_t k = 0; k < std::max(r.probes.size(), model_probes.size()); ++k) {
        if (k >= r.probes.size() || k >= model_probes.size() || !(r.probes[k] == model_probes[k]))
            throw Failure(at + "probe " + std::to_string(k) + ": rtl " + describe(r.probes, k) + " model " +
                          describe(model_probes, k));
        if (r.probes[k].scope != model_probes[k].scope)
            throw Failure(at + "probe " + std::to_string(k) + " scope: rtl " +
                          (r.probes[k].scope == 1 ? "region" : "line") + " model " +
                          (model_probes[k].scope == 1 ? "region" : "line"));
    }

    // Forwards next: a dirty line that went through memory instead of FwdData,
    // or the reverse, can leave the same stable state. The model's event has
    // no dirty flag: a forward answers a GetM (dirty) exactly when the record
    // is a WRITE, and a GetS (clean) otherwise.
    std::vector<ForwardReport> model_forwards;
    for (const auto& e : step.events)
        if (e.kind == EventKind::FwdData)
            model_forwards.push_back({e.agent, e.transaction->requester, e.line, record.op == Op::Write});
    for (std::size_t k = 0; k < std::max(r.forwards.size(), model_forwards.size()); ++k)
        if (k >= r.forwards.size() || k >= model_forwards.size() || !(r.forwards[k] == model_forwards[k]))
            throw Failure(at + "FwdData " + std::to_string(k) + ": rtl " + describe(r.forwards, k) + " model " +
                          describe(model_forwards, k));

    for (std::uint32_t a = 0; a < c.agent_count; ++a) {
        const auto& cache = snap.caches[a];
        for (std::size_t s = 0; s < cache.slots.size(); ++s) {
            const auto& m = cache.slots[s];
            const auto& x = *r.slots[a][s];
            const auto where = at + "cache " + std::to_string(a) + " slot " + std::to_string(s) + " ";
            const auto state = static_cast<unsigned>(m.state);
            if (x.state != state)
                throw Failure(where + "state: rtl " + cache_state(x.state) + " model " + cache_state(state));
            if (x.dirty != unsigned{m.dirty})
                throw Failure(where + "dirty: rtl " + std::to_string(x.dirty) + " model " +
                              std::to_string(m.dirty));
            if (m.state == CacheState::I) continue; // Stale tag and data are allowed.
            if (x.line != m.line) throw Failure(where + "line: rtl " + hex(x.line) + " model " + hex(m.line));
            const auto diff = first_byte_difference(x.data, m.data);
            if (!diff.empty()) throw Failure(where + "data " + diff);
        }
        compare_replacement(r, r.cache_sets[a], cache.replacement, c.cache_ways,
                            at + "cache " + std::to_string(a) + " ");
    }

    for (std::size_t s = 0; s < snap.directory.size(); ++s) {
        const auto& m = snap.directory[s];
        const auto& x = *r.entries[s];
        const auto where = at + "directory slot " + std::to_string(s) + " ";
        if (x.valid != unsigned{m.valid})
            throw Failure(where + "valid: rtl " + std::to_string(x.valid) + " model " + std::to_string(m.valid));
        if (!m.valid) continue; // Stale line, state and mask are allowed.
        if (x.line != m.base) throw Failure(where + "line: rtl " + hex(x.line) + " model " + hex(m.base));
        const auto state = static_cast<unsigned>(m.state);
        if (x.state != state)
            throw Failure(where + "state: rtl " + dir_state(x.state) + " model " + dir_state(state));
        if (x.mask != m.mask) throw Failure(where + "mask: rtl " + hex(x.mask) + " model " + hex(m.mask));
    }
    compare_replacement(r, r.dir_sets, snap.directory_replacement, r.directory_ways(), at + "directory ");

    if (c.mode == Mode::Dual) {
        for (std::size_t s = 0; s < snap.dual_regions.size(); ++s) {
            const auto& m = snap.dual_regions[s];
            const auto& x = *r.regions[s];
            const auto where = at + "region slot " + std::to_string(s) + " ";
            if (x.valid != unsigned{m.valid})
                throw Failure(where + "valid: rtl " + std::to_string(x.valid) + " model " +
                              std::to_string(m.valid));
            if (!m.valid) continue; // Stale base, owner and presence are allowed.
            if (x.base != m.base) throw Failure(where + "base: rtl " + hex(x.base) + " model " + hex(m.base));
            if (x.owner != m.owner)
                throw Failure(where + "owner: rtl " + std::to_string(x.owner) + " model " +
                              std::to_string(m.owner));
            const auto bypass = static_cast<unsigned>(m.bypass);
            if (x.bypass != bypass)
                throw Failure(where + "bypass: rtl " + bypass_state(x.bypass) + " model " + bypass_state(bypass));
            for (std::size_t i = 0; i < m.presence.size(); ++i) {
                const bool rtl = (*x.presence[i / 32] >> (i % 32)) & 1u;
                if (rtl != m.presence[i])
                    throw Failure(where + "presence line " + std::to_string(i) + ": rtl " +
                                  std::to_string(rtl) + " model " + std::to_string(m.presence[i]));
            }
        }
        compare_replacement(r, r.region_sets, snap.dual_region_replacement, c.directory_region_ways,
                            at + "region ");
    }

    for (std::size_t a = 0; a < r.tags.size(); ++a) {
        const auto& table = snap.bypass_tables[a];
        const auto table_at = at + "bypass table " + std::to_string(a) + " ";
        for (std::size_t s = 0; s < table.slots.size(); ++s) {
            const auto& m = table.slots[s];
            const auto& x = *r.tags[a][s];
            const auto where = table_at + "slot " + std::to_string(s) + " ";
            if (x.valid != unsigned{m.valid})
                throw Failure(where + "valid: rtl " + std::to_string(x.valid) + " model " + std::to_string(m.valid));
            if (m.valid && x.base != m.base)
                throw Failure(where + "base: rtl " + hex(x.base) + " model " + hex(m.base));
            if (m.valid && x.m != unsigned{m.m})
                throw Failure(where + "m: rtl " + std::to_string(x.m) + " model " + std::to_string(m.m));
        }
        compare_replacement(r, r.tag_sets[a], table.replacement, c.owner_bypass_ways, table_at);
    }

    for (std::size_t w = 0; w < r.split_filter_words.size(); ++w) {
        std::uint32_t model = 0;
        for (std::size_t i = 0; i < 32 && 32 * w + i < snap.split_filter.size(); ++i)
            model |= std::uint32_t{snap.split_filter[32 * w + i]} << i;
        if (*r.split_filter_words[w] != model)
            throw Failure(at + "split filter word " + std::to_string(w) + ": rtl " + hex(*r.split_filter_words[w]) +
                          " model " + hex(model));
    }
    if (split_filter(c) && *r.split_filter_count != snap.split_filter_commits)
        throw Failure(at + "split filter count: rtl " + std::to_string(*r.split_filter_count) + " model " +
                      std::to_string(snap.split_filter_commits));
    for (std::size_t b = 0; b < r.hidden_counters.size(); ++b)
        if (*r.hidden_counters[b] != snap.hidden_counters.at(b))
            throw Failure(at + "hidden counter " + std::to_string(b) + ": rtl " +
                          std::to_string(*r.hidden_counters[b]) + " model " + std::to_string(snap.hidden_counters[b]));

    // MemWrite order is observable: each probe's dirty lines are streamed in
    // address order, after any cache replacement and before the demand grant.
    std::vector<std::uint64_t> model_writes;
    for (const auto& e : step.events)
        if (e.kind == EventKind::MemWrite) model_writes.push_back(e.line);
    for (std::size_t k = 0; k < std::max(r.mem_writes.size(), model_writes.size()); ++k) {
        const auto rtl = k < r.mem_writes.size() ? "line " + hex(r.mem_writes[k].first) : "none";
        const auto model = k < model_writes.size() ? "line " + hex(model_writes[k]) : "none";
        if (k >= r.mem_writes.size() || k >= model_writes.size() ||
            r.mem_writes[k].first != model_writes[k])
            throw Failure(at + "memory write " + std::to_string(k) + ": rtl " + rtl + " model " + model);
        // A line is written at most once per record in the accepted serialized
        // protocol, so the completion snapshot retains each event's data.
        const auto& w = r.mem_writes[k];
        const auto found = snap.memory.find(w.first);
        const auto data = found == snap.memory.end() ? Bytes(c.line_bytes) : found->second;
        const auto diff = first_byte_difference(w.second, data);
        if (!diff.empty()) throw Failure(at + "memory line " + hex(w.first) + " data " + diff);
    }

    // Cumulative counters through this record: every diagnostics_v4 counter,
    // the byte counts and link totals derived from the RTL's message counts.
    for (const auto& e : step.events) {
        if (e.kind == EventKind::ProbeI && e.sweep) ++r.sweeps[static_cast<std::size_t>(e.cause)];
        if (e.kind == EventKind::ProbeDone && e.held_mask) ++r.held_masks[static_cast<std::size_t>(e.cause)];
    }
    const auto rtl_counts = with_traffic_bytes(c, r.counters, r.sweeps, r.held_masks, at);
    auto model_counts = counter_values(r.metrics.counters());
    const auto v4 = v4_counter_values(r.metrics.v4_counters());
    model_counts.insert(model_counts.end(), v4.begin(), v4.end());
    for (const auto& m : model_counts) {
        const auto rtl = rtl_counts.at(m.first);
        if (rtl != m.second)
            throw Failure(at + "counter " + m.first + ": rtl " + std::to_string(rtl) + " model " +
                          std::to_string(m.second));
    }
}

} // namespace

extern "C" {

int dgc_open(const char* config_path, const char* trace_path, unsigned int* record_count) {
    run.reset();
    failed = false;
    last_error.clear();
    return guarded("dgc_open", [&] {
        if (!config_path || !trace_path || !record_count) throw Failure("null argument");
        const auto config = parse_file(config_path, [](std::istream& in) { return parse_config(in); });
        validate_rtl_subset(config);
        auto records = parse_file(trace_path, [&](std::istream& in) { return parse_trace(in, config); });
        if (records.size() > std::numeric_limits<unsigned int>::max()) throw InputError("trace too long");
        const auto count = static_cast<unsigned int>(records.size());
        run = std::make_unique<Run>(config, std::move(records));
        *record_count = count;
    });
}

const char* dgc_last_error() { return last_error.c_str(); }

int dgc_config_field(const char* name, unsigned long long* value) {
    return guarded("dgc_config_field", [&] {
        if (!run) throw Failure("no open run; call dgc_open first");
        if (!name || !value) throw Failure("null argument");
        const auto& c = run->config;
        const std::map<std::string, std::uint64_t> fields{
            {"mode", static_cast<std::uint64_t>(c.mode)},
            {"memory_bytes", c.memory_bytes}, {"line_bytes", c.line_bytes},
            {"region_lines", c.region_lines}, {"agent_count", c.agent_count},
            {"cpu_agents", c.cpu_agents}, {"cpu_cache_lines", c.cpu_cache_lines},
            {"accel_cache_lines", c.accel_cache_lines}, {"cache_ways", c.cache_ways},
            {"directory_line_entries", c.directory_line_entries},
            {"directory_line_ways", c.directory_line_ways},
            {"directory_region_entries", c.directory_region_entries},
            {"directory_region_ways", c.directory_region_ways},
            {"replacement", static_cast<std::uint64_t>(c.replacement)},
            {"read_grant", static_cast<std::uint64_t>(c.read_grant)},
            {"dirty_transfer", static_cast<std::uint64_t>(c.dirty_transfer)},
            {"upgrade_grant", static_cast<std::uint64_t>(c.upgrade_grant)},
            {"clean_eviction", static_cast<std::uint64_t>(c.clean_eviction)},
            {"owner_bypass_entries", c.owner_bypass_entries}, {"owner_bypass_ways", c.owner_bypass_ways},
            {"region_entry", static_cast<std::uint64_t>(c.region_entry)},
            {"dual_merge", static_cast<std::uint64_t>(c.dual_merge)},
            {"dual_pool_entries", c.dual_pool_entries}, {"dual_pool_ways", c.dual_pool_ways},
            {"bypass_resync", static_cast<std::uint64_t>(c.bypass_resync)},
            {"split_filter_bits", c.split_filter_bits}, {"split_filter_period", c.split_filter_period},
            {"filter_hashes", c.filter_hashes}, {"hidden_filter_buckets", c.hidden_filter_buckets},
            {"hidden_filter_counter_bits", c.hidden_filter_counter_bits}, {"seed", c.seed}};
        const auto found = fields.find(name);
        if (found == fields.end()) throw Failure(std::string("unknown config field ") + name);
        *value = found->second;
    });
}

int dgc_record(unsigned int index, unsigned int* seq, unsigned int* agent, unsigned int* op,
               unsigned long long* addr, unsigned long long* size, unsigned long long* value,
               unsigned int* has_value, unsigned int* peer) {
    return guarded("dgc_record", [&] {
        auto& r = current();
        if (!seq || !agent || !op || !addr || !size || !value || !has_value || !peer)
            throw Failure("null argument");
        if (index >= r.records.size())
            throw Failure("index " + std::to_string(index) + " out of range; trace has " +
                          std::to_string(r.records.size()) + " records");
        const auto& rec = r.records[index];
        *seq = rec.seq;
        *agent = rec.agent;
        *op = static_cast<unsigned int>(rec.op);
        *addr = rec.address;
        *size = rec.size;
        *value = rec.value.value_or(0);
        *has_value = rec.value ? 1 : 0;
        *peer = rec.peer.value_or(0);
    });
}

int dgc_mem_write(unsigned long long line, const dgc_word_t* data, unsigned int nbytes) {
    return guarded("dgc_mem_write", [&] {
        auto& r = current();
        r.require_pending();
        if (line % r.config.line_bytes != 0 || line >= r.config.memory_bytes)
            throw Failure("line " + hex(line) + " is not an aligned line address in memory");
        r.mem_writes.emplace_back(line, r.line_bytes(data, nbytes));
    });
}

int dgc_probe(unsigned int agent, unsigned long long line, unsigned int invalidate, unsigned int scope) {
    return guarded("dgc_probe", [&] {
        auto& r = current();
        r.require_pending();
        if (agent >= r.config.agent_count) throw Failure("probe to agent " + std::to_string(agent) + " out of range");
        if (line % r.config.line_bytes != 0 || line >= r.config.memory_bytes)
            throw Failure("probe line " + hex(line) + " is not an aligned line address in memory");
        if (invalidate > 1) throw Failure("probe invalidate " + std::to_string(invalidate) + " is not 0 or 1");
        if (scope > 1) throw Failure("probe scope " + std::to_string(scope) + " is not 0 or 1");
        const auto unit_bytes = r.config.line_bytes * (scope == 1 ? r.config.region_lines : 1);
        if (line % unit_bytes != 0)
            throw Failure("probe base " + hex(line) + " is not an aligned region address");
        r.probes.push_back({agent, line, invalidate == 1, scope});
    });
}

int dgc_fwd_data(unsigned int holder, unsigned int requester, unsigned long long line, unsigned int dirty) {
    return guarded("dgc_fwd_data", [&] {
        auto& r = current();
        r.require_pending();
        if (holder >= r.config.agent_count || requester >= r.config.agent_count || holder == requester)
            throw Failure("FwdData from agent " + std::to_string(holder) + " to agent " +
                          std::to_string(requester) + " out of range");
        if (line % r.config.line_bytes != 0 || line >= r.config.memory_bytes)
            throw Failure("FwdData line " + hex(line) + " is not an aligned line address in memory");
        if (dirty > 1) throw Failure("FwdData dirty " + std::to_string(dirty) + " is not 0 or 1");
        r.forwards.push_back({holder, requester, line, dirty == 1});
    });
}

int dgc_cache_slot(unsigned int agent, unsigned int slot, unsigned int state, unsigned int dirty,
                   unsigned long long line, const dgc_word_t* data, unsigned int nbytes) {
    return guarded("dgc_cache_slot", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "cache " + std::to_string(agent) + " slot " + std::to_string(slot);
        if (agent >= r.config.agent_count || slot >= cache_lines(r.config, agent))
            throw Failure(where + " out of range");
        if (state > static_cast<unsigned>(CacheState::M) || dirty > 1)
            throw Failure(where + ": invalid state " + std::to_string(state) + " or dirty " +
                          std::to_string(dirty));
        auto& report = r.slots[agent][slot];
        if (report) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        report = SlotReport{state, dirty, line, r.line_bytes(data, nbytes)};
    });
}

int dgc_cache_replacement(unsigned int agent, unsigned int set, unsigned int word, unsigned int bits) {
    return guarded("dgc_cache_replacement", [&] {
        auto& r = current();
        if (agent >= r.config.agent_count) throw Failure("agent " + std::to_string(agent) + " out of range");
        report_replacement(r, r.cache_sets[agent], r.config.cache_ways, "cache " + std::to_string(agent), set,
                           word, bits);
    });
}

int dgc_dir_entry(unsigned int slot, unsigned int valid, unsigned long long line, unsigned int state,
                  unsigned int mask) {
    return guarded("dgc_dir_entry", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "directory slot " + std::to_string(slot);
        if (slot >= r.entries.size()) throw Failure(where + " out of range");
        if (valid > 1 || state > static_cast<unsigned>(DirectoryState::M) ||
            mask >= (1u << r.config.agent_count))
            throw Failure(where + ": invalid valid " + std::to_string(valid) + ", state " +
                          std::to_string(state) + " or mask " + hex(mask));
        if (r.entries[slot]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        r.entries[slot] = EntryReport{valid, line, state, mask};
    });
}

int dgc_dir_replacement(unsigned int set, unsigned int word, unsigned int bits) {
    return guarded("dgc_dir_replacement", [&] {
        auto& r = current();
        report_replacement(r, r.dir_sets, r.directory_ways(), "directory", set, word, bits);
    });
}

int dgc_region_entry(unsigned int slot, unsigned int valid, unsigned long long base, unsigned int owner,
                     unsigned int bypass) {
    return guarded("dgc_region_entry", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "region slot " + std::to_string(slot);
        if (slot >= r.regions.size()) throw Failure(where + " out of range");
        if (valid > 1 || owner >= r.config.agent_count || bypass > static_cast<unsigned>(BypassState::Revoked))
            throw Failure(where + ": invalid valid " + std::to_string(valid) + ", owner " +
                          std::to_string(owner) + " or bypass " + std::to_string(bypass));
        if (r.regions[slot]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        const auto words = (r.config.region_lines + 31) / 32;
        r.regions[slot] =
            RegionReport{valid, base, owner, bypass, std::vector<std::optional<std::uint32_t>>(words)};
    });
}

int dgc_region_presence(unsigned int slot, unsigned int word, unsigned int bits) {
    return guarded("dgc_region_presence", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "region slot " + std::to_string(slot) + " presence word " + std::to_string(word);
        if (slot >= r.regions.size()) throw Failure("region slot " + std::to_string(slot) + " out of range");
        if (!r.regions[slot])
            throw Failure("region slot " + std::to_string(slot) + " presence reported before its entry");
        auto& words = r.regions[slot]->presence;
        if (word >= words.size()) throw Failure(where + " out of range");
        const auto lines = r.config.region_lines;
        if (word == words.size() - 1 && lines % 32 != 0 && (bits >> (lines % 32)) != 0)
            throw Failure(where + ": bits " + hex(bits) + " set at or above line " + std::to_string(lines));
        if (words[word]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        words[word] = bits;
    });
}

int dgc_region_replacement(unsigned int set, unsigned int word, unsigned int bits) {
    return guarded("dgc_region_replacement", [&] {
        auto& r = current();
        if (r.regions.empty()) throw Failure("region replacement reported outside dual mode");
        if (dual_pool(r.config))
            throw Failure("region replacement reported with the shared pool, whose state is the directory table's");
        report_replacement(r, r.region_sets, r.config.directory_region_ways, "region", set, word, bits);
    });
}

int dgc_bypass_tag(unsigned int agent, unsigned int slot, unsigned int valid, unsigned long long base,
                   unsigned int m) {
    return guarded("dgc_bypass_tag", [&] {
        auto& r = current();
        r.require_pending();
        if (r.tags.empty()) throw Failure("bypass tag reported with the owner bypass and region buffer off");
        const auto where = "bypass table " + std::to_string(agent) + " slot " + std::to_string(slot);
        if (agent >= r.tags.size() || slot >= r.tags[agent].size()) throw Failure(where + " out of range");
        if (valid > 1 || m > 1)
            throw Failure(where + ": invalid valid " + std::to_string(valid) + " or m " + std::to_string(m));
        auto& report = r.tags[agent][slot];
        if (report) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        report = TagReport{valid, base, m};
    });
}

int dgc_bypass_replacement(unsigned int agent, unsigned int set, unsigned int word, unsigned int bits) {
    return guarded("dgc_bypass_replacement", [&] {
        auto& r = current();
        if (r.tags.empty()) throw Failure("bypass replacement reported with the owner bypass and region buffer off");
        if (agent >= r.tag_sets.size()) throw Failure("agent " + std::to_string(agent) + " out of range");
        report_replacement(r, r.tag_sets[agent], r.config.owner_bypass_ways, "bypass table " + std::to_string(agent),
                           set, word, bits);
    });
}

int dgc_split_filter(unsigned int word, unsigned int bits) {
    return guarded("dgc_split_filter", [&] {
        auto& r = current();
        r.require_pending();
        if (!split_filter(r.config)) throw Failure("split filter reported with the recently-split filter off");
        const auto where = "split filter word " + std::to_string(word);
        if (word >= r.split_filter_words.size()) throw Failure(where + " out of range");
        const auto m = r.config.split_filter_bits;
        if (word == r.split_filter_words.size() - 1 && m % 32 != 0 && (bits >> (m % 32)) != 0)
            throw Failure(where + ": bits " + hex(bits) + " set at or above bit " + std::to_string(m));
        if (r.split_filter_words[word]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        r.split_filter_words[word] = bits;
    });
}

int dgc_split_filter_count(unsigned int count) {
    return guarded("dgc_split_filter_count", [&] {
        auto& r = current();
        r.require_pending();
        if (!split_filter(r.config)) throw Failure("split filter count reported with the recently-split filter off");
        if (r.split_filter_count)
            throw Failure("split filter count reported twice for seq " + std::to_string(r.next));
        r.split_filter_count = count;
    });
}

int dgc_hidden_counter(unsigned int bucket, unsigned int value) {
    return guarded("dgc_hidden_counter", [&] {
        auto& r = current();
        r.require_pending();
        if (!non_inclusive(r.config)) throw Failure("hidden counter reported with the non-inclusive filter off");
        const auto where = "hidden counter " + std::to_string(bucket);
        if (bucket >= r.hidden_counters.size()) throw Failure(where + " out of range");
        if (r.hidden_counters[bucket]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        r.hidden_counters[bucket] = value;
    });
}

int dgc_complete(unsigned int seq, unsigned long long rdata) {
    return guarded("dgc_complete", [&] {
        auto& r = current();
        r.require_pending();
        if (seq != r.next)
            throw Failure("expected seq " + std::to_string(r.next) + ", got " + std::to_string(seq));
        const std::string at = "seq " + std::to_string(seq) + " ";
        for (std::uint32_t a = 0; a < r.config.agent_count; ++a) {
            for (std::size_t s = 0; s < r.slots[a].size(); ++s)
                if (!r.slots[a][s])
                    throw Failure(at + "cache " + std::to_string(a) + " slot " + std::to_string(s) +
                                  " not reported");
            require_reported(r.cache_sets[a], "cache " + std::to_string(a), at);
        }
        for (std::size_t s = 0; s < r.entries.size(); ++s)
            if (!r.entries[s]) throw Failure(at + "directory slot " + std::to_string(s) + " not reported");
        require_reported(r.dir_sets, "directory", at);
        for (std::size_t s = 0; s < r.regions.size(); ++s) {
            if (!r.regions[s]) throw Failure(at + "region slot " + std::to_string(s) + " not reported");
            for (std::size_t w = 0; w < r.regions[s]->presence.size(); ++w)
                if (!r.regions[s]->presence[w])
                    throw Failure(at + "region slot " + std::to_string(s) + " presence word " +
                                  std::to_string(w) + " not reported");
        }
        require_reported(r.region_sets, "region", at);
        for (std::size_t a = 0; a < r.tags.size(); ++a) {
            const auto table = "bypass table " + std::to_string(a);
            for (std::size_t s = 0; s < r.tags[a].size(); ++s)
                if (!r.tags[a][s]) throw Failure(at + table + " slot " + std::to_string(s) + " not reported");
            require_reported(r.tag_sets[a], table, at);
        }
        for (std::size_t w = 0; w < r.split_filter_words.size(); ++w)
            if (!r.split_filter_words[w])
                throw Failure(at + "split filter word " + std::to_string(w) + " not reported");
        if (split_filter(r.config) && !r.split_filter_count) throw Failure(at + "split filter count not reported");
        for (std::size_t b = 0; b < r.hidden_counters.size(); ++b)
            if (!r.hidden_counters[b]) throw Failure(at + "hidden counter " + std::to_string(b) + " not reported");
        for (const auto& name : reported_counters())
            if (!r.counters.count(name)) throw Failure(at + "counter " + name + " not reported");
        if (r.next > 0 && r.edges.has_value() != !r.record_cycles.empty())
            throw Failure(at + (r.edges ? "cycles reported, but not for earlier records" :
                                          "cycles not reported, but reported for earlier records"));

        const auto& record = r.records[r.next];
        StepResult step;
        ModelSnapshot snap;
        try {
            step = r.model.apply(record);
            snap = r.model.snapshot();
            r.board.observe(record, step, snap);
            r.metrics.observe(step);
        } catch (const std::exception& e) {
            throw Failure(at + "model failure (not an RTL mismatch): " + e.what());
        }

        for (unsigned i = 0; i < 8; ++i) {
            const auto rtl = static_cast<std::uint8_t>(rdata >> (8 * i));
            const auto model = record.op == Op::Read && i < record.size ? step.read_bytes[i] : std::uint8_t{0};
            if (rtl != model)
                throw Failure(at + "read data byte " + std::to_string(i) + ": rtl " + hex(rtl) +
                              " model " + hex(model));
        }
        compare(r, record, step, snap);
        if (r.edges) r.record_cycles.push_back({record.op, r.edges->first, r.edges->second});
        ++r.next;
        r.clear_reports();
    });
}

int dgc_counter(const char* name, unsigned long long value) {
    return guarded("dgc_counter", [&] {
        auto& r = current();
        r.require_pending();
        if (!name) throw Failure("null argument");
        if (!reported_counters().count(name)) throw Failure(std::string("unknown counter ") + name);
        if (!r.counters.emplace(name, value).second)
            throw Failure(std::string("counter ") + name + " reported twice for seq " + std::to_string(r.next));
    });
}

int dgc_cycles(unsigned long long issue, unsigned long long completion) {
    return guarded("dgc_cycles", [&] {
        auto& r = current();
        r.require_pending();
        if (r.edges) throw Failure("cycles reported twice for seq " + std::to_string(r.next));
        // The driver is serial: each record issues after the previous one
        // completed and completes at a later edge than it issued.
        if (completion <= issue)
            throw Failure("seq " + std::to_string(r.next) + " completion edge " + std::to_string(completion) +
                          " is not after issue edge " + std::to_string(issue));
        if (!r.record_cycles.empty() && issue <= r.record_cycles.back().completion)
            throw Failure("seq " + std::to_string(r.next) + " issue edge " + std::to_string(issue) +
                          " is not after the previous completion edge " +
                          std::to_string(r.record_cycles.back().completion));
        r.edges.emplace(issue, completion);
    });
}

int dgc_finish(unsigned long long fairness_bound_cycles, unsigned long long watchdog_cycles,
               unsigned long long simulation_seed, const char* out_path) {
    return guarded("dgc_finish", [&] {
        auto& r = current();
        if (!out_path || !*out_path) throw Failure("missing output path");
        if (r.next != r.records.size())
            throw Failure(std::to_string(r.next) + " of " + std::to_string(r.records.size()) +
                          " records complete");
        // Every record, counters included, has been compared, and
        // require_pending refuses reports once every record is complete.
        const ReplayResult result{r.metrics.counters(), r.metrics.v4_counters(), r.records.size(),
                                  r.model.snapshot()};
        const RtlRun rtl{fairness_bound_cycles, watchdog_cycles, simulation_seed, r.record_cycles};
        std::ostringstream json;
        write_result_json(json, r.config, result, &rtl);
        const std::string path(out_path), temp = path + ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << json.str();
            out.close(); // A close-time error (NFS) must not leave a truncated result.
            if (!out) {
                std::remove(temp.c_str());
                throw Failure(temp + ": cannot write the result");
            }
        }
        if (std::rename(temp.c_str(), path.c_str()) != 0) {
            std::remove(temp.c_str());
            throw Failure(path + ": cannot write the result");
        }
        r.finished = true;
    });
}

} // extern "C"
