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

// Tripwire: a new Counters field must be added below (and to the test), or the
// RTL result would carry a model value nobody compared.
static_assert(sizeof(Counters) == 18 * sizeof(std::uint64_t), "update counter_values for new counters");

// The counters an RTL run must report, under their result JSON names.
std::vector<std::pair<std::string, std::uint64_t>> counter_values(const Counters& c) {
    return {{"read_ops", c.read_ops},
            {"write_ops", c.write_ops},
            {"handoff_ops", c.handoff_ops},
            {"cache_read_hits", c.cache_read_hits},
            {"cache_write_hits", c.cache_write_hits},
            {"cache_data_misses", c.cache_data_misses},
            {"cache_permission_misses", c.cache_permission_misses},
            {"directory_demand_lookups", c.directory_demand_lookups},
            {"directory_release_lookups", c.directory_release_lookups},
            {"memory_line_reads", c.memory_line_reads},
            {"memory_line_writes", c.memory_line_writes},
            {"downgraded_lines", c.downgraded_lines},
            {"invalidated_lines.coherence", c.invalidated_lines.coherence},
            {"invalidated_lines.cache_replacement", c.invalidated_lines.cache_replacement},
            {"invalidated_lines.directory_replacement", c.invalidated_lines.directory_replacement},
            {"dirty_writeback_lines.coherence", c.dirty_writeback_lines.coherence},
            {"dirty_writeback_lines.cache_replacement", c.dirty_writeback_lines.cache_replacement},
            {"dirty_writeback_lines.directory_replacement", c.dirty_writeback_lines.directory_replacement}};
}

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

struct ProbeReport {
    unsigned agent{};
    std::uint64_t line{};
    bool invalidate{};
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
    LineModel model;
    ByteScoreboard board;
    Metrics metrics;
    std::size_t next{}; // Index of the record dgc_complete expects.
    bool finished{};

    // Reports for record `next`, cleared when it completes.
    std::vector<std::vector<std::optional<SlotReport>>> slots;
    std::vector<std::optional<std::uint64_t>> cache_next;
    std::vector<std::optional<EntryReport>> entries;
    std::optional<std::uint64_t> dir_next;
    std::vector<std::pair<std::uint64_t, Bytes>> mem_writes;
    std::vector<ProbeReport> probes; // In acceptance order.
    std::map<std::string, std::uint64_t> counters; // Cumulative through record `next`.

    Run(const Config& c, std::vector<TraceRecord> r)
        : config(c), records(std::move(r)), model(config), board(config) { clear_reports(); }

    void clear_reports() {
        slots.assign(config.agent_count,
                     std::vector<std::optional<SlotReport>>(config.cache_lines_per_agent));
        cache_next.assign(config.agent_count, std::nullopt);
        entries.assign(config.directory_line_entries, std::nullopt);
        dir_next.reset();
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
            model_probes.push_back({e.agent, e.line, e.kind == EventKind::ProbeI});
    for (std::size_t k = 0; k < std::max(r.probes.size(), model_probes.size()); ++k)
        if (k >= r.probes.size() || k >= model_probes.size() || !(r.probes[k] == model_probes[k]))
            throw Failure(at + "probe " + std::to_string(k) + ": rtl " + describe(r.probes, k) + " model " +
                          describe(model_probes, k));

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
        if (x.line != m.line) throw Failure(where + "line: rtl " + hex(x.line) + " model " + hex(m.line));
        const auto state = static_cast<unsigned>(m.state);
        if (x.state != state)
            throw Failure(where + "state: rtl " + dir_state(x.state) + " model " + dir_state(state));
        if (x.mask != m.mask) throw Failure(where + "mask: rtl " + hex(x.mask) + " model " + hex(m.mask));
    }
    if (*r.dir_next != snap.directory_next_slot)
        throw Failure(at + "directory pointer: rtl " + std::to_string(*r.dir_next) + " model " +
                      std::to_string(snap.directory_next_slot));

    // The written lines must match the model's MemWrite events as a multiset.
    std::map<std::uint64_t, std::pair<unsigned, unsigned>> writes; // line -> (rtl, model)
    for (const auto& w : r.mem_writes) ++writes[w.first].first;
    for (const auto& e : step.events)
        if (e.kind == EventKind::MemWrite) ++writes[e.line].second;
    for (const auto& w : writes)
        if (w.second.first != w.second.second)
            throw Failure(at + "memory line " + hex(w.first) + " writes: rtl " +
                          std::to_string(w.second.first) + " model " + std::to_string(w.second.second));
    // In line mode the model writes a line at most once per record, so the
    // count check above holds the RTL to that too; every write must carry the
    // line's final data. Region mode, with several writes per probe, keeps this.
    for (const auto& w : r.mem_writes) {
        const auto found = snap.memory.find(w.first);
        const auto model = found == snap.memory.end() ? Bytes(c.line_bytes) : found->second;
        const auto diff = first_byte_difference(w.second, model);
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
        if (config.mode != Mode::Line) throw InputError("mode: RTL comparison supports only line mode");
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
            {"schema_version", c.schema_version}, {"mode", static_cast<std::uint64_t>(c.mode)},
            {"agent_count", c.agent_count}, {"address_bits", c.address_bits},
            {"memory_bytes", c.memory_bytes}, {"line_bytes", c.line_bytes},
            {"region_lines", c.region_lines}, {"cache_lines_per_agent", c.cache_lines_per_agent},
            {"directory_line_entries", c.directory_line_entries},
            {"directory_region_entries", c.directory_region_entries}, {"seed", c.seed}};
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

int dgc_probe(unsigned int agent, unsigned long long line, unsigned int invalidate) {
    return guarded("dgc_probe", [&] {
        auto& r = current();
        r.require_pending();
        if (agent >= r.config.agent_count) throw Failure("probe to agent " + std::to_string(agent) + " out of range");
        if (line % r.config.line_bytes != 0 || line >= r.config.memory_bytes)
            throw Failure("probe line " + hex(line) + " is not an aligned line address in memory");
        if (invalidate > 1) throw Failure("probe invalidate " + std::to_string(invalidate) + " is not 0 or 1");
        r.probes.push_back({agent, line, invalidate == 1});
    });
}

int dgc_cache_slot(unsigned int agent, unsigned int slot, unsigned int state, unsigned int dirty,
                   unsigned long long line, const dgc_word_t* data, unsigned int nbytes) {
    return guarded("dgc_cache_slot", [&] {
        auto& r = current();
        r.require_pending();
        const auto where = "cache " + std::to_string(agent) + " slot " + std::to_string(slot);
        if (agent >= r.config.agent_count || slot >= r.config.cache_lines_per_agent)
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
        if (agent >= r.config.agent_count) throw Failure("agent " + std::to_string(agent) + " out of range");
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
        if (slot >= r.config.directory_line_entries) throw Failure(where + " out of range");
        if (valid > 1 || state > static_cast<unsigned>(DirectoryState::M) ||
            mask >= (1u << r.config.agent_count))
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
            if (!r.cache_next[a]) throw Failure(at + "cache " + std::to_string(a) + " pointer not reported");
        }
        for (std::size_t s = 0; s < r.entries.size(); ++s)
            if (!r.entries[s]) throw Failure(at + "directory slot " + std::to_string(s) + " not reported");
        if (!r.dir_next) throw Failure(at + "directory pointer not reported");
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
