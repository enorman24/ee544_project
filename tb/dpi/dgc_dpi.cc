// DPI-C adapter: see dgc_dpi.hpp for the lifecycle and comparison rules.
#include "dgc_dpi.hpp"

#include "dgc/result.hpp"
#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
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
    std::vector<std::optional<std::uint32_t>> presence; // 32 lines per word.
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

std::string describe(const std::vector<ProbeReport>& probes, std::size_t k) {
    if (k >= probes.size()) return "none";
    const auto& p = probes[k];
    return std::string(p.invalidate ? "ProbeI" : "ProbeS") + " cache " + std::to_string(p.agent) + " line " +
           hex(p.line);
}

struct Run {
    Config config;
    std::vector<TraceRecord> records;
    CoherenceModel model;
    ByteScoreboard board;
    Metrics metrics;
    std::size_t next{}; // Index of the record dgc_complete expects.
    bool finished{};

    // Reports for record `next`, cleared when it completes.
    std::vector<std::vector<std::optional<SlotReport>>> slots;
    std::vector<std::optional<std::uint64_t>> cache_next;
    std::vector<std::optional<EntryReport>> entries;
    std::optional<std::uint64_t> dir_next;
    std::vector<std::optional<RegionReport>> regions; // Dual mode only; empty otherwise.
    std::optional<std::uint64_t> region_next;
    std::vector<std::pair<std::uint64_t, Bytes>> mem_writes;
    std::vector<ProbeReport> probes; // In acceptance order.
    std::map<std::string, std::uint64_t> counters; // Cumulative through record `next`.

    Run(const Config& c, std::vector<TraceRecord> r)
        : config(c), records(std::move(r)), model(config), board(config) { clear_reports(); }

    void clear_reports() {
        slots.assign(agent_count, std::vector<std::optional<SlotReport>>(config.cache_lines_per_agent));
        cache_next.assign(agent_count, std::nullopt);
        // Dual mode's directory table is its line table; its region table is separate.
        entries.assign(config.mode == Mode::Region ? config.directory_region_entries :
                       config.directory_line_entries, std::nullopt);
        dir_next.reset();
        regions.assign(config.mode == Mode::Dual ? config.directory_region_entries : 0, std::nullopt);
        region_next.reset();
        mem_writes.clear();
        probes.clear();
        counters.clear();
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

void compare(Run& r, const TraceRecord& record, const StepResult& step, const ModelSnapshot& snap) {
    const std::string at = "seq " + std::to_string(record.seq) + " ";
    const auto& c = r.config;

    // Probes first: a missing or extra probe is the cause of any state
    // difference it leaves. Compared in order, because the protocol fixes it
    // (a replaced entry's holders, then the demand's targets, each in agent-ID
    // order). A probe to a cache without the line changes no state, so only
    // this check sees it.
    std::vector<ProbeReport> model_probes;
    for (const auto& e : step.events)
        if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI)
            model_probes.push_back({e.agent, e.line, e.kind == EventKind::ProbeI,
                                    c.mode == Mode::Region ? 1u : 0u});
    for (std::size_t k = 0; k < std::max(r.probes.size(), model_probes.size()); ++k) {
        if (k >= r.probes.size() || k >= model_probes.size() || !(r.probes[k] == model_probes[k]))
            throw Failure(at + "probe " + std::to_string(k) + ": rtl " + describe(r.probes, k) + " model " +
                          describe(model_probes, k));
        if (r.probes[k].scope != model_probes[k].scope)
            throw Failure(at + "probe " + std::to_string(k) + " scope: rtl " +
                          (r.probes[k].scope == 1 ? "region" : "line") + " model " +
                          (model_probes[k].scope == 1 ? "region" : "line"));
    }

    for (std::uint32_t a = 0; a < agent_count; ++a) {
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
        if (*r.cache_next[a] != cache.next_slot)
            throw Failure(at + "cache " + std::to_string(a) + " pointer: rtl " +
                          std::to_string(*r.cache_next[a]) + " model " + std::to_string(cache.next_slot));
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
    if (*r.dir_next != snap.directory_next_slot)
        throw Failure(at + "directory pointer: rtl " + std::to_string(*r.dir_next) + " model " +
                      std::to_string(snap.directory_next_slot));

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
            for (std::size_t i = 0; i < m.presence.size(); ++i) {
                const bool rtl = (*x.presence[i / 32] >> (i % 32)) & 1u;
                if (rtl != m.presence[i])
                    throw Failure(where + "presence line " + std::to_string(i) + ": rtl " +
                                  std::to_string(rtl) + " model " + std::to_string(m.presence[i]));
            }
        }
        if (*r.region_next != snap.dual_region_next_slot)
            throw Failure(at + "region pointer: rtl " + std::to_string(*r.region_next) + " model " +
                          std::to_string(snap.dual_region_next_slot));
    }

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

    // Cumulative counters through this record.
    for (const auto& m : counter_values(r.metrics.counters())) {
        const auto rtl = r.counters.at(m.first);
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
        if (config.mode == Mode::Software)
            throw InputError("DPI adapter supports only line, region and dual modes");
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
            {"region_lines", c.region_lines}, {"cache_lines_per_agent", c.cache_lines_per_agent},
            {"directory_line_entries", c.directory_line_entries},
            {"directory_region_entries", c.directory_region_entries},
            {"read_grant", static_cast<std::uint64_t>(c.read_grant)}, {"seed", c.seed}};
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
        if (agent >= agent_count) throw Failure("probe to agent " + std::to_string(agent) + " out of range");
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

int dgc_cache_slot(unsigned int agent, unsigned int slot, unsigned int state, unsigned int dirty,
                   unsigned long long line, const dgc_word_t* data, unsigned int nbytes) {
    return guarded("dgc_cache_slot", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "cache " + std::to_string(agent) + " slot " + std::to_string(slot);
        if (agent >= agent_count || slot >= r.config.cache_lines_per_agent)
            throw Failure(where + " out of range");
        if (state > static_cast<unsigned>(CacheState::M) || dirty > 1)
            throw Failure(where + ": invalid state " + std::to_string(state) + " or dirty " +
                          std::to_string(dirty));
        auto& report = r.slots[agent][slot];
        if (report) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        report = SlotReport{state, dirty, line, r.line_bytes(data, nbytes)};
    });
}

int dgc_cache_pointer(unsigned int agent, unsigned int next) {
    return guarded("dgc_cache_pointer", [&] {
        auto& r = current();
        r.require_pending();
        if (agent >= agent_count) throw Failure("agent " + std::to_string(agent) + " out of range");
        if (r.cache_next[agent])
            throw Failure("cache " + std::to_string(agent) + " pointer reported twice for seq " +
                          std::to_string(r.next));
        r.cache_next[agent] = next;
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
            mask >= (1u << agent_count))
            throw Failure(where + ": invalid valid " + std::to_string(valid) + ", state " +
                          std::to_string(state) + " or mask " + hex(mask));
        if (r.entries[slot]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        r.entries[slot] = EntryReport{valid, line, state, mask};
    });
}

int dgc_dir_pointer(unsigned int next) {
    return guarded("dgc_dir_pointer", [&] {
        auto& r = current();
        r.require_pending();
        if (r.dir_next) throw Failure("directory pointer reported twice for seq " + std::to_string(r.next));
        r.dir_next = next;
    });
}

int dgc_region_entry(unsigned int slot, unsigned int valid, unsigned long long base, unsigned int owner) {
    return guarded("dgc_region_entry", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "region slot " + std::to_string(slot);
        if (slot >= r.regions.size()) throw Failure(where + " out of range");
        if (valid > 1 || owner >= agent_count)
            throw Failure(where + ": invalid valid " + std::to_string(valid) + " or owner " +
                          std::to_string(owner));
        if (r.regions[slot]) throw Failure(where + " reported twice for seq " + std::to_string(r.next));
        const auto words = (r.config.region_lines + 31) / 32;
        r.regions[slot] = RegionReport{valid, base, owner, std::vector<std::optional<std::uint32_t>>(words)};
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

int dgc_region_pointer(unsigned int next) {
    return guarded("dgc_region_pointer", [&] {
        auto& r = current();
        r.require_pending();
        if (r.regions.empty()) throw Failure("region pointer reported outside dual mode");
        if (r.region_next)
            throw Failure("region pointer reported twice for seq " + std::to_string(r.next));
        r.region_next = next;
    });
}

int dgc_complete(unsigned int seq, unsigned long long rdata) {
    return guarded("dgc_complete", [&] {
        auto& r = current();
        r.require_pending();
        if (seq != r.next)
            throw Failure("expected seq " + std::to_string(r.next) + ", got " + std::to_string(seq));
        const std::string at = "seq " + std::to_string(seq) + " ";
        for (std::uint32_t a = 0; a < agent_count; ++a) {
            for (std::size_t s = 0; s < r.slots[a].size(); ++s)
                if (!r.slots[a][s])
                    throw Failure(at + "cache " + std::to_string(a) + " slot " + std::to_string(s) +
                                  " not reported");
            if (!r.cache_next[a]) throw Failure(at + "cache " + std::to_string(a) + " pointer not reported");
        }
        for (std::size_t s = 0; s < r.entries.size(); ++s)
            if (!r.entries[s]) throw Failure(at + "directory slot " + std::to_string(s) + " not reported");
        if (!r.dir_next) throw Failure(at + "directory pointer not reported");
        for (std::size_t s = 0; s < r.regions.size(); ++s) {
            if (!r.regions[s]) throw Failure(at + "region slot " + std::to_string(s) + " not reported");
            for (std::size_t w = 0; w < r.regions[s]->presence.size(); ++w)
                if (!r.regions[s]->presence[w])
                    throw Failure(at + "region slot " + std::to_string(s) + " presence word " +
                                  std::to_string(w) + " not reported");
        }
        if (!r.regions.empty() && !r.region_next) throw Failure(at + "region pointer not reported");
        for (const auto& m : counter_values(Counters{}))
            if (!r.counters.count(m.first)) throw Failure(at + "counter " + m.first + " not reported");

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
        ++r.next;
        r.clear_reports();
    });
}

int dgc_counter(const char* name, unsigned long long value) {
    return guarded("dgc_counter", [&] {
        auto& r = current();
        r.require_pending();
        if (!name) throw Failure("null argument");
        bool known = false;
        for (const auto& c : counter_values(Counters{})) known = known || c.first == name;
        if (!known) throw Failure(std::string("unknown counter ") + name);
        if (!r.counters.emplace(name, value).second)
            throw Failure(std::string("counter ") + name + " reported twice for seq " + std::to_string(r.next));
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
        const ReplayResult result{r.metrics.counters(), r.records.size(), r.model.snapshot()};
        const RtlRun rtl{fairness_bound_cycles, watchdog_cycles, simulation_seed};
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
