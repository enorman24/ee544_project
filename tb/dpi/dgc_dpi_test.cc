// Tests for the DPI-C adapter, without VCS (make model-dpi-test, also part of
// make model-test). A second CoherenceModel in the test plays the RTL: its state
// after each record is reported through the real extern "C" functions. That
// proves the adapter, not any RTL, so most groups then change one reported
// field and require a mismatch naming the right seq and field.
//
// Environment (set by Make): DGC_DPI_TEST_TRACES, the generated tiny-preset
// traces separated by spaces; DGC_DPI_TEST_DIR, a scratch directory.
#include "dgc_dpi.hpp"

#include "dgc/metrics.hpp"
#include "dgc/result.hpp"

#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace dgc;

unsigned checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    if (!condition) throw std::runtime_error(what);
}
#define CHECK(condition) check((condition), #condition)

const std::string handoff_config = "configs/default.yml";
const std::string handoff_trace = "workloads/tests/producer-consumer-v1.trace";
const std::string evict_config = "configs/line/line-evict.yml";
const std::string evict_trace = "workloads/tests/line-evict-v1.trace";

std::string err() { return dgc_last_error(); }

void expect_fail(int rc, const std::string& part) {
    check(rc != 0, "call succeeded; expected failure containing '" + part + "'");
    check(err().find(part) != std::string::npos, "error lacks '" + part + "': " + err());
}

std::string env(const char* name) {
    const char* value = std::getenv(name);
    if (!value || !*value) throw std::runtime_error(std::string(name) + " is not set; run through make");
    return value;
}

std::string write_file(const std::string& name, const std::string& text) {
    const auto path = env("DGC_DPI_TEST_DIR") + "/" + name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) throw std::runtime_error("cannot write " + path);
    return path;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Config load_config(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return parse_config(in);
}

std::vector<TraceRecord> load_trace(const std::string& path, const Config& c) {
    std::ifstream in(path, std::ios::binary);
    return parse_trace(in, c);
}

// The SV packed-vector word layout the adapter documents.
std::vector<dgc_word_t> words(const Bytes& bytes) {
    std::vector<dgc_word_t> w((bytes.size() + 3) / 4);
    for (std::size_t i = 0; i < bytes.size(); ++i) w[i / 4] |= dgc_word_t{bytes[i]} << (8 * (i % 4));
    return w;
}

// The "RTL" state for one record: everything the testbench would report.
struct Fake {
    TraceRecord rec;
    StepResult step;
    ModelSnapshot snap;
    unsigned long long rdata{};
    std::vector<std::pair<std::uint64_t, Bytes>> writes;
    std::vector<std::tuple<unsigned, std::uint64_t, unsigned, unsigned>> probes; // agent, base, invalidate, scope
    std::vector<std::tuple<unsigned, unsigned, std::uint64_t, unsigned>> forwards; // holder, requester, line, dirty
    Counters counters;        // cumulative through rec
    V4Counters v4;            // cumulative through rec
    std::string skip_counter; // not reported, for completeness tests
    std::size_t skip_hidden_counter = std::numeric_limits<std::size_t>::max(); // likewise
};

std::uint64_t counter(const Fake& f, const std::string& name);
extern const std::vector<std::string> counter_names;

// One table's replacement state in the dgc_cache_replacement word layout,
// reported set by set through `call(set, word, bits)`.
int report_sets(const ReplacementState& state, const Config& c, std::size_t sets, std::uint64_t ways,
                const std::function<int(unsigned, unsigned, unsigned)>& call) {
    for (std::size_t set = 0; set < sets; ++set) {
        std::vector<unsigned> bits(1);
        if (c.replacement == Replacement::RoundRobin) {
            bits[0] = static_cast<unsigned>(state.next_way[set]);
        } else {
            bits.assign((ways + 31) / 32, 0);
            const auto nodes = static_cast<std::size_t>(ways - 1);
            for (std::size_t n = 0; n < nodes; ++n)
                bits[n / 32] |= unsigned{state.tree[set * nodes + n]} << (n % 32);
        }
        for (std::size_t word = 0; word < bits.size(); ++word)
            if (const int rc = call(static_cast<unsigned>(set), static_cast<unsigned>(word), bits[word])) return rc;
    }
    return 0;
}

std::uint64_t directory_ways(const Config& c) {
    return c.mode == Mode::Region ? c.directory_region_ways
         : dual_pool(c) ? c.dual_pool_ways : c.directory_line_ways;
}

int report(const Fake& f, const Config& c) {
    for (std::uint32_t a = 0; a < c.agent_count; ++a) {
        const auto& cache = f.snap.caches[a];
        for (std::size_t s = 0; s < cache.slots.size(); ++s) {
            const auto& slot = cache.slots[s];
            const auto data = slot.data.empty() ? Bytes(c.line_bytes) : slot.data;
            const auto w = words(data);
            if (const int rc = dgc_cache_slot(a, static_cast<unsigned>(s), static_cast<unsigned>(slot.state),
                                              slot.dirty, slot.line, w.data(),
                                              static_cast<unsigned>(data.size())))
                return rc;
        }
        if (const int rc = report_sets(cache.replacement, c, cache.slots.size() / c.cache_ways, c.cache_ways,
                                       [a](unsigned set, unsigned word, unsigned bits) {
                                           return dgc_cache_replacement(a, set, word, bits);
                                       }))
            return rc;
    }
    for (std::size_t s = 0; s < f.snap.directory.size(); ++s) {
        const auto& e = f.snap.directory[s];
        if (const int rc = dgc_dir_entry(static_cast<unsigned>(s), e.valid, e.base,
                                         static_cast<unsigned>(e.state), e.mask))
            return rc;
    }
    if (const int rc = report_sets(f.snap.directory_replacement, c, f.snap.directory.size() / directory_ways(c),
                                   directory_ways(c), dgc_dir_replacement))
        return rc;
    for (std::size_t s = 0; s < f.snap.dual_regions.size(); ++s) {
        const auto& e = f.snap.dual_regions[s];
        if (const int rc = dgc_region_entry(static_cast<unsigned>(s), e.valid, e.base, e.owner,
                                            static_cast<unsigned>(e.bypass)))
            return rc;
        for (std::size_t word = 0; word * 32 < e.presence.size(); ++word) {
            unsigned bits = 0;
            for (std::size_t i = 0; i < 32 && word * 32 + i < e.presence.size(); ++i)
                bits |= unsigned{e.presence[word * 32 + i]} << i;
            if (const int rc = dgc_region_presence(static_cast<unsigned>(s), static_cast<unsigned>(word), bits))
                return rc;
        }
    }
    // The pool's one state per set went out above as the directory table's.
    if (!dual_pool(c))
        if (const int rc = report_sets(f.snap.dual_region_replacement, c,
                                       f.snap.dual_regions.size() / c.directory_region_ways,
                                       c.directory_region_ways, dgc_region_replacement))
            return rc;
    for (std::uint32_t a = 0; a < f.snap.bypass_tables.size(); ++a) {
        const auto& table = f.snap.bypass_tables[a];
        for (std::size_t s = 0; s < table.slots.size(); ++s)
            if (const int rc = dgc_bypass_tag(a, static_cast<unsigned>(s), table.slots[s].valid, table.slots[s].base,
                                              table.slots[s].m))
                return rc;
        if (const int rc = report_sets(table.replacement, c, table.slots.size() / c.owner_bypass_ways,
                                       c.owner_bypass_ways, [a](unsigned set, unsigned word, unsigned bits) {
                                           return dgc_bypass_replacement(a, set, word, bits);
                                       }))
            return rc;
    }
    if (split_filter(c)) {
        for (std::size_t word = 0; word * 32 < f.snap.split_filter.size(); ++word) {
            unsigned bits = 0;
            for (std::size_t i = 0; i < 32 && word * 32 + i < f.snap.split_filter.size(); ++i)
                bits |= unsigned{f.snap.split_filter[word * 32 + i]} << i;
            if (const int rc = dgc_split_filter(static_cast<unsigned>(word), bits)) return rc;
        }
        if (const int rc = dgc_split_filter_count(static_cast<unsigned>(f.snap.split_filter_commits))) return rc;
    }
    for (std::size_t b = 0; b < f.snap.hidden_counters.size(); ++b)
        if (b != f.skip_hidden_counter)
            if (const int rc = dgc_hidden_counter(static_cast<unsigned>(b), f.snap.hidden_counters[b])) return rc;
    for (const auto& name : counter_names)
        if (name != f.skip_counter)
            if (const int rc = dgc_counter(name.c_str(), counter(f, name))) return rc;
    for (const auto& w : f.writes) {
        const auto data = words(w.second);
        if (const int rc = dgc_mem_write(w.first, data.data(), static_cast<unsigned>(w.second.size())))
            return rc;
    }
    for (const auto& p : f.probes)
        if (const int rc = dgc_probe(std::get<0>(p), std::get<1>(p), std::get<2>(p), std::get<3>(p))) return rc;
    for (const auto& w : f.forwards)
        if (const int rc = dgc_fwd_data(std::get<0>(w), std::get<1>(w), std::get<2>(w), std::get<3>(w))) return rc;
    return 0;
}

// What the testbench reports: every diagnostics_v3 counter, the v4 scalars
// and each traffic_by_opcode message count but the prefetch cause's and the
// ReadNC to AckNC opcodes', which the RTL never sends; not the derived byte and
// link counts.
bool reported(const std::string& name) {
    const std::string messages = ".messages";
    const bool nc = name.compare(0, 18, "traffic_by_opcode.") == 0 && name.find("NC.", 18) != std::string::npos;
    return name.compare(0, 8, "traffic_") != 0 ||
           (name.compare(0, 18, "traffic_by_opcode.") == 0 && name.find(".prefetch.") == std::string::npos && !nc &&
            name.compare(name.size() - messages.size(), messages.size(), messages) == 0);
}

const std::vector<std::string> counter_names = [] {
    std::vector<std::string> names;
    for (const auto& item : counter_values(Counters{})) names.push_back(item.first);
    for (const auto& item : v4_counter_values(V4Counters{}))
        if (reported(item.first)) names.push_back(item.first);
    return names;
}();

std::uint64_t counter(const Fake& f, const std::string& name) {
    for (const auto& item : counter_values(f.counters))
        if (item.first == name) return item.second;
    for (const auto& item : v4_counter_values(f.v4))
        if (item.first == name) return item.second;
    throw std::runtime_error("bad counter name " + name);
}

// An open adapter run plus the reference model that plays the RTL.
struct Session {
    Config cfg;
    std::vector<TraceRecord> recs;
    CoherenceModel model;
    Metrics metrics;
    std::size_t i{};

    Session(const std::string& config_path, const std::string& trace_path)
        : cfg(load_config(config_path)), recs(load_trace(trace_path, cfg)), model(cfg), metrics(cfg) {
        unsigned n = 0;
        const auto rc = dgc_open(config_path.c_str(), trace_path.c_str(), &n);
        check(rc == 0, "dgc_open: " + err());
        CHECK(n == recs.size());
    }

    Fake next() {
        Fake f;
        f.rec = recs[i++];
        f.step = model.apply(f.rec);
        f.snap = model.snapshot();
        metrics.observe(f.step);
        f.counters = metrics.counters();
        f.v4 = metrics.v4_counters();
        for (std::size_t b = 0; b < f.step.read_bytes.size(); ++b)
            f.rdata |= static_cast<unsigned long long>(f.step.read_bytes[b]) << (8 * b);
        for (const auto& e : f.step.events) {
            if (e.kind == EventKind::MemWrite) f.writes.emplace_back(e.line, f.snap.memory.at(e.line));
            // A sectored entry's demand probes have LINE scope; probe_scope pins this.
            if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI)
                f.probes.emplace_back(e.agent, e.line, e.kind == EventKind::ProbeI ? 1u : 0u,
                                      (cfg.mode == Mode::Region &&
                                       !(sectored_region(cfg) && e.cause == Cause::Coherence)) ||
                                              e.sweep
                                          ? 1u
                                          : 0u);
            // The RTL's dirty flag comes from the probe: ProbeI, sent for a WRITE's GetM.
            if (e.kind == EventKind::FwdData)
                f.forwards.emplace_back(e.agent, e.transaction->requester, e.line,
                                        f.rec.op == Op::Write ? 1u : 0u);
        }
        return f;
    }

    int submit(const Fake& f) {
        const int rc = report(f, cfg);
        return rc ? rc : dgc_complete(f.rec.seq, f.rdata);
    }

    void run_all() {
        while (i < recs.size()) {
            const auto f = next();
            check(submit(f) == 0, "seq " + std::to_string(f.rec.seq) + ": " + err());
        }
    }
};

// Runs records before seq unchanged, changes record seq, and requires the
// mismatch "seq <seq> <what>".
void expect_mismatch(std::uint32_t seq, const std::function<void(Fake&)>& mutate, const std::string& what,
                     const std::string& config = handoff_config, const std::string& trace = handoff_trace) {
    Session s(config, trace);
    while (s.i < seq) CHECK(s.submit(s.next()) == 0);
    auto f = s.next();
    mutate(f);
    expect_fail(s.submit(f), "seq " + std::to_string(seq) + " " + what);
}

void expect_pass(std::uint32_t seq, const std::function<void(Fake&)>& mutate) {
    Session s(handoff_config, handoff_trace);
    while (s.i < seq) CHECK(s.submit(s.next()) == 0);
    auto f = s.next();
    mutate(f);
    check(s.submit(f) == 0, "seq " + std::to_string(seq) + ": " + err());
}

// ---- Groups ----

void handoff() {
    Session s(handoff_config, handoff_trace);
    unsigned seq, agent, op, has_value, peer;
    unsigned long long addr, size, value;
    CHECK(dgc_record(2, &seq, &agent, &op, &addr, &size, &value, &has_value, &peer) == 0);
    CHECK(seq == 2 && agent == 0 && op == static_cast<unsigned>(Op::Handoff) && addr == 0x1000);
    CHECK(size == 64 && value == 0 && has_value == 0 && peer == 1);
    CHECK(dgc_record(0, &seq, &agent, &op, &addr, &size, &value, &has_value, &peer) == 0);
    CHECK(op == static_cast<unsigned>(Op::Write) && value == 0x1122334455667788ULL && has_value == 1);
    CHECK(size == 8 && peer == 0 && addr == 0x1000);
    const auto& c = s.cfg;
    const std::vector<std::pair<std::string, std::uint64_t>> fields{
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
        {"dual_pool_entries", c.dual_pool_entries}, {"dual_pool_ways", c.dual_pool_ways}, {"seed", c.seed}};
    for (const auto& f : fields) {
        unsigned long long field = ~0ULL;
        check(dgc_config_field(f.first.c_str(), &field) == 0 && field == f.second, "config field " + f.first);
    }

    s.run_all();
    const auto path = env("DGC_DPI_TEST_DIR") + "/handoff-result.json";
    check(dgc_finish(7, 900, 42, path.c_str()) == 0, err());

    // The RTL result is the model result JSON (diagnostics_v4) with backend
    // rtl, plus an rtl object.
    std::ostringstream model_json;
    write_result_json(model_json, s.cfg,
                      {s.metrics.counters(), s.metrics.v4_counters(), s.recs.size(), s.model.snapshot()});
    auto expected = model_json.str();
    const std::string backend = "\"backend\": \"model\"";
    expected.replace(expected.find(backend), backend.size(), "\"backend\": \"rtl\"");
    expected.replace(expected.rfind("\n}"), 2,
                     ",\n  \"rtl\": {\n    \"fairness_bound_cycles\": 7,\n    \"watchdog_cycles\": 900,\n"
                     "    \"simulation_seed\": 42\n  }\n}");
    CHECK(read_file(path) == expected);
    CHECK(expected.find("\"memory_line_writes\": 2,") != std::string::npos);
    CHECK(expected.find("\"completed_records\": 7,") != std::string::npos);
    CHECK(expected.find("\"measurement_scope\": \"diagnostics_v4\",") != std::string::npos);

    expect_fail(dgc_complete(7, 0), "run already finished");
}

void presets() {
    std::istringstream list(env("DGC_DPI_TEST_TRACES"));
    unsigned count = 0;
    for (std::string trace; list >> trace; ++count) {
        Session s(handoff_config, trace);
        CHECK(s.recs.size() > 100);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/preset-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, trace + ": " + err());
    }
    CHECK(count == 4);
    // The eviction trace end to end (releases, directory replacement, and
    // a two-target victim probe).
    Session s(evict_config, evict_trace);
    s.run_all();
    const auto path = env("DGC_DPI_TEST_DIR") + "/evict-result.json";
    check(dgc_finish(1, 1, 0, path.c_str()) == 0, "line-evict: " + err());
}

void region() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"configs/region/region-default.yml", handoff_trace},
        {"configs/region/region-default.yml", "workloads/tests/region-read-sharing-v1.trace"},
        {"configs/region/region-default.yml", "workloads/tests/region-collateral-downgrade-v1.trace"},
        {"configs/region/region-default.yml", "workloads/tests/region-false-invalidation-v1.trace"},
        {"configs/region/region-default.yml", "workloads/tests/region-upgrade-promotion-v1.trace"},
        {"configs/region/region-default.yml", "workloads/tests/region-owner-miss-v1.trace"},
        {"configs/region/region-default.yml", "workloads/tests/region-boundary-v1.trace"},
        {"configs/region/region-evict.yml", "workloads/tests/region-release-v1.trace"},
        {"configs/region/region-evict.yml", "workloads/tests/region-table-evict-v1.trace"},
        {"configs/region/region-evict.yml", evict_trace}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        CHECK(s.cfg.directory_line_entries != s.cfg.directory_region_entries);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/region-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
        CHECK(read_file(path).find("\"mode\": \"region\"") != std::string::npos);
    }

    // Dirty lines occupy slots in reverse address order. Both ProbeS and
    // inclusive replacement must return their bytes in ascending address order.
    const auto trace = write_file("region-multi-dirty.trace",
        "DGTRACE 1\n0 0 WRITE 0x1080 8 0x33 -\n1 0 WRITE 0x1000 8 0x11 -\n"
        "2 0 WRITE 0x1040 8 0x22 -\n3 1 READ 0x10c0 8 0x0 -\n"
        "4 1 READ 0x1000 8 0x11 -\n5 1 READ 0x1040 8 0x22 -\n"
        "6 1 READ 0x1080 8 0x33 -\n");
    {
        Session s("configs/region/region-default.yml", trace);
        while (s.i < 3) CHECK(s.submit(s.next()) == 0);
        const auto f = s.next();
        CHECK(f.writes.size() == 3);
        CHECK(f.writes[0].first == 0x1000 && f.writes[0].second[0] == 0x11);
        CHECK(f.writes[1].first == 0x1040 && f.writes[1].second[0] == 0x22);
        CHECK(f.writes[2].first == 0x1080 && f.writes[2].second[0] == 0x33);
        CHECK(s.submit(f) == 0);
        s.run_all();
    }
    expect_mismatch(3, [](Fake& f) { std::swap(f.writes.at(0), f.writes.at(1)); },
                    "memory write 0: rtl line 0x1040 model line 0x1000",
                    "configs/region/region-default.yml", trace);
    expect_mismatch(3, [](Fake& f) { f.writes.at(2).second[63] ^= 1; },
                    "memory line 0x1080 data byte 63", "configs/region/region-default.yml", trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(3).valid = true; },
                    "directory slot 3 valid: rtl 1 model 0", "configs/region/region-default.yml", trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.pop_back(); },
                    "directory slot 3 not reported", "configs/region/region-default.yml", trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory_replacement.next_way[0] = 3; },
                    "directory set 0 pointer: rtl 3 model 1", "configs/region/region-default.yml", trace);
    {
        Session s("configs/region/region-default.yml", trace);
        expect_fail(dgc_dir_entry(4, 0, 0, 0, 0), "directory slot 4 out of range");
    }

    // E greater than L catches accidental bounds on L as well as arrays sized
    // from L. Every region entry must be reported, even if it is invalid.
    auto text = read_file("configs/region/region-default.yml");
    for (const auto& field : {"directory_line_entries", "directory_line_ways"}) {
        const auto key = std::string(field) + ": 16";
        text.replace(text.find(key), key.size(), std::string(field) + ": 1");
    }
    const auto more_regions = write_file("region-more-than-lines.yml", text);
    {
        Session s(more_regions, trace);
        s.run_all();
    }
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(3).valid = true; },
                    "directory slot 3 valid: rtl 1 model 0", more_regions, trace);

    // A one-entry region table forces an inclusive ProbeI with three dirty
    // returns. This is distinct from the demand's ProbeS exercised above.
    text = read_file("configs/region/region-default.yml");
    for (const auto& field : {"directory_region_entries", "directory_region_ways"}) {
        const auto key = std::string(field) + ": 4";
        text.replace(text.find(key), key.size(), std::string(field) + ": 1");
    }
    const auto one_region = write_file("region-one-entry.yml", text);
    auto replacement_text = read_file(trace);
    replacement_text.replace(replacement_text.find("3 1 READ 0x10c0"), 15, "3 1 READ 0x1100");
    const auto replacement = write_file("region-multi-dirty-replacement.trace", replacement_text);
    {
        Session s(one_region, replacement);
        while (s.i < 3) CHECK(s.submit(s.next()) == 0);
        const auto f = s.next();
        CHECK(f.probes.size() == 1 && std::get<2>(f.probes[0]) == 1);
        CHECK(f.writes.size() == 3);
        CHECK(f.writes[0].first == 0x1000 && f.writes[0].second[0] == 0x11);
        CHECK(f.writes[1].first == 0x1040 && f.writes[1].second[0] == 0x22);
        CHECK(f.writes[2].first == 0x1080 && f.writes[2].second[0] == 0x33);
        CHECK(s.submit(f) == 0);
        s.run_all();
    }
    expect_mismatch(3, [](Fake& f) { std::swap(f.writes.at(1), f.writes.at(2)); },
                    "memory write 1: rtl line 0x1080 model line 0x1040", one_region, replacement);
}

void dual() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"configs/dual/dual-default.yml", handoff_trace},
        {"configs/dual/dual-default.yml", "workloads/tests/dual-private-v1.trace"},
        {"configs/dual/dual-one-slot.yml", "workloads/tests/dual-release-v1.trace"},
        {"configs/dual/dual-small-e.yml", "workloads/tests/dual-region-evict-v1.trace"},
        {"configs/dual/dual-default.yml", "workloads/tests/dual-line-precedence-v1.trace"},
        {"configs/dual/dual-default.yml", "workloads/tests/dual-split-absent-v1.trace"},
        {"configs/dual/dual-default.yml", "workloads/tests/dual-split-empties-v1.trace"},
        {"configs/dual/dual-default.yml", "workloads/tests/dual-split-read-v1.trace"},
        {"configs/dual/dual-small-l.yml", "workloads/tests/dual-split-victim-v1.trace"},
        {"configs/dual/dual-default.yml", "workloads/tests/dual-split-write-v1.trace"},
        {"configs/dual/dual-default.yml", "workloads/tests/region-collateral-downgrade-v1.trace"},
        {"configs/dual/dual-default.yml", evict_trace}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/dual-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
        CHECK(read_file(path).find("\"mode\": \"dual\"") != std::string::npos);
    }

    const auto private_trace = "workloads/tests/dual-private-v1.trace";
    const std::string dual_config = "configs/dual/dual-default.yml";
    // After seq 0 the CPU owns region 0x1000 in slot 0 with line 0 present.
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(0).presence.at(2) = true; },
                    "region slot 0 presence line 2: rtl 1 model 0", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(0).presence.at(0) = false; },
                    "region slot 0 presence line 0: rtl 0 model 1", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(0).owner = 1; },
                    "region slot 0 owner: rtl 1 model 0", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(0).base = 0x2000; },
                    "region slot 0 base: rtl 0x2000 model 0x1000", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(0).valid = false; },
                    "region slot 0 valid: rtl 0 model 1", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(3).valid = true; },
                    "region slot 3 valid: rtl 1 model 0", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_region_replacement.next_way[0] = 0; },
                    "region set 0 pointer: rtl 0 model 1", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.pop_back(); },
                    "region slot 3 not reported", dual_config, private_trace);
    // The line table is sized by L (16), not E (4), in dual mode.
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(15).valid = true; },
                    "directory slot 15 valid: rtl 1 model 0", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.pop_back(); },
                    "directory slot 15 not reported", dual_config, private_trace);
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_entry(4, 0, 0, 0, 0), "region slot 4 out of range");
    }
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_entry(0, 1, 0x1000, 2, 0), "invalid valid 1, owner 2 or bypass 0");
    }
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_entry(0, 1, 0x1000, 0, 3), "invalid valid 1, owner 0 or bypass 3");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0, 0) == 0);
        expect_fail(dgc_region_entry(1, 0, 0, 0, 0), "region slot 1 reported twice");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0, 0) == 0);
        CHECK(dgc_region_presence(1, 0, 0) == 0);
        expect_fail(dgc_region_presence(1, 0, 0), "region slot 1 presence word 0 reported twice");
    }
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_presence(1, 0, 0), "presence reported before its entry");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0, 0) == 0);
        expect_fail(dgc_region_presence(1, 1, 0), "presence word 1 out of range");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0, 0) == 0);
        expect_fail(dgc_region_presence(1, 0, 0x10), "set at or above line 4");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_replacement(0, 0, 0) == 0);
        expect_fail(dgc_region_replacement(0, 0, 0), "region set 0 replacement word 0 reported twice");
    }
    // An unreported presence word names the slot and word.
    {
        Session s(dual_config, private_trace);
        auto f = s.next();
        f.snap.dual_regions.clear();
        CHECK(report(f, s.cfg) == 0);
        for (unsigned slot = 0; slot < 4; ++slot) {
            CHECK(dgc_region_entry(slot, 0, 0, 0, 0) == 0);
            if (slot != 2) CHECK(dgc_region_presence(slot, 0, 0) == 0);
        }
        CHECK(dgc_region_replacement(0, 0, 1) == 0);
        expect_fail(dgc_complete(f.rec.seq, f.rdata), "seq 0 region slot 2 presence word 0 not reported");
    }
    // Outside dual mode there is no region table.
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_region_entry(0, 0, 0, 0, 0), "region slot 0 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_region_replacement(0, 0, 0), "region replacement reported outside dual mode");
    }
    {
        Session s("configs/region/region-default.yml", handoff_trace);
        expect_fail(dgc_region_entry(0, 0, 0, 0, 0), "region slot 0 out of range");
    }

    // R = 64 needs two presence words. The trace owns lines 1 and 33 of region
    // 0x1000 (line 33 is bit 1 of word 1) and then splits line 33 away.
    auto text = read_file(dual_config);
    const auto key = std::string("region_lines: 4");
    text.replace(text.find(key), key.size(), "region_lines: 64");
    const auto wide_config = write_file("dual-r64.yml", text);
    const auto wide_trace = write_file("dual-r64.trace",
        "DGTRACE 1\n0 0 WRITE 0x1040 8 0x11 -\n1 0 WRITE 0x1840 8 0x22 -\n"
        "2 1 READ 0x1840 8 0x22 -\n3 1 WRITE 0x1040 8 0x33 -\n4 0 READ 0x1040 8 0x33 -\n");
    {
        Session s(wide_config, wide_trace);
        s.next();
        const auto f = s.next();
        const auto& presence = f.snap.dual_regions.at(0).presence;
        CHECK(presence.size() == 64 && presence[1] && presence[33]);
    }
    {
        Session s(wide_config, wide_trace);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/dual-r64-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, "dual-r64: " + err());
    }
    expect_mismatch(1, [](Fake& f) { f.snap.dual_regions.at(0).presence.at(33) = false; },
                    "region slot 0 presence line 33: rtl 0 model 1", wide_config, wide_trace);
    expect_mismatch(1, [](Fake& f) { f.snap.dual_regions.at(0).presence.at(34) = true; },
                    "region slot 0 presence line 34: rtl 1 model 0", wide_config, wide_trace);
    expect_mismatch(1, [](Fake& f) { f.snap.dual_regions.at(0).presence.at(63) = true; },
                    "region slot 0 presence line 63: rtl 1 model 0", wide_config, wide_trace);
    expect_mismatch(1, [](Fake& f) { f.snap.dual_regions.at(0).presence.at(1) = false; },
                    "region slot 0 presence line 1: rtl 0 model 1", wide_config, wide_trace);
    {
        Session s(wide_config, wide_trace);
        CHECK(dgc_region_entry(0, 0, 0, 0, 0) == 0);
        CHECK(dgc_region_presence(0, 1, 0xffffffff) == 0);
        expect_fail(dgc_region_presence(0, 2, 0), "presence word 2 out of range");
    }
}

// The owner bypass (0008): each agent's bypass table and its replacement state
// are reported exactly when the bypass is on, and the region entry's bypass
// state is compared. The traces are two hand-counted bypass traces on their
// replay_test configs (workloads/tests/README.md, Owner bypass): one
// round_robin table of four ways, and tree_plru tables of two sets.
void bypass() {
    const auto config = [](const std::string& name, const std::vector<std::pair<std::string, std::string>>& fields) {
        auto text = read_file("configs/dual/dual-default.yml");
        for (const auto& field : fields) {
            const auto begin = text.find("\n" + field.first + ": ") + 1;
            text.replace(begin, text.find('\n', begin) - begin, field.first + ": " + field.second);
        }
        return write_file(name, text);
    };
    const auto grant_config = config("bypass4w4.yml", {{"owner_bypass_entries", "4"}, {"owner_bypass_ways", "4"}});
    const auto plru_config = config("bypass2w2-plru.yml",
        {{"owner_bypass_entries", "2"}, {"owner_bypass_ways", "2"}, {"directory_region_entries", "8"},
         {"directory_region_ways", "8"}, {"cpu_cache_lines", "16"}, {"accel_cache_lines", "4"},
         {"cache_ways", "4"}, {"replacement", "tree_plru"}});
    const std::string grant = "workloads/tests/owner-bypass-grant-v1.trace";
    for (const auto& item : std::vector<std::pair<std::string, std::string>>{
             {grant_config, grant}, {plru_config, "workloads/tests/owner-bypass-tag-replacement-v1.trace"}}) {
        Session s(item.first, item.second);
        CHECK(s.model.snapshot().bypass_tables.size() == 2);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/bypass-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
    }
    // Sweeps: REGION-scope ProbeIs whose header carries the R-bit mask. At
    // R = 16 that header is 12 bytes against 10, so the derived bytes depend on
    // the sweeps the adapter takes from the model.
    const auto sweep_trace = std::string("workloads/tests/owner-bypass-sweep-v1.trace");
    const auto small_e = [](const std::string& name, const std::string& lines) {
        auto text = read_file("configs/dual/dual-small-e.yml");
        for (const auto& field : std::vector<std::pair<std::string, std::string>>{
                 {"owner_bypass_entries", "4"}, {"owner_bypass_ways", "4"}, {"region_lines", lines}}) {
            const auto begin = text.find("\n" + field.first + ": ") + 1;
            text.replace(begin, text.find('\n', begin) - begin, field.first + ": " + field.second);
        }
        return write_file(name, text);
    };
    for (const auto& sweep_config : {small_e("sweep-r4.yml", "4"), small_e("sweep-r16.yml", "16")}) {
        {
            Session s(sweep_config, sweep_trace);
            s.run_all();
            const auto path = env("DGC_DPI_TEST_DIR") + "/sweep-result.json";
            check(dgc_finish(1, 1, 0, path.c_str()) == 0, sweep_config + ": " + err());
        }
        // The first record with a sweep: its scope reported as line fails, and so
        // do fewer ProbeI messages of the sweep's cause than the model's sweeps.
        // mutate returns the expected error after "seq <seq> ".
        const auto first_sweep = [&](const std::function<std::string(Fake&, std::size_t)>& mutate) {
            Session s(sweep_config, sweep_trace);
            while (s.i < s.recs.size()) {
                auto f = s.next();
                for (std::size_t k = 0, probe = 0; k < f.step.events.size(); ++k) {
                    const auto& e = f.step.events[k];
                    if (e.kind != EventKind::ProbeS && e.kind != EventKind::ProbeI) continue;
                    if (e.sweep) {
                        const auto what = mutate(f, probe);
                        expect_fail(s.submit(f), "seq " + std::to_string(f.rec.seq) + " " + what);
                        return;
                    }
                    ++probe;
                }
                CHECK(s.submit(f) == 0);
            }
            check(false, "no sweep in " + sweep_trace);
        };
        first_sweep([](Fake& f, std::size_t probe) {
            std::get<3>(f.probes.at(probe)) = 0;
            return "probe " + std::to_string(probe) + " scope: rtl line model region";
        });
        first_sweep([](Fake& f, std::size_t) {
            f.v4.traffic_by_opcode[static_cast<std::size_t>(Opcode::ProbeI)]
                                  [static_cast<std::size_t>(Cause::DirectoryReplacement)].messages = 0;
            return std::string("counter traffic_by_opcode.ProbeI.directory_replacement.messages 0 is below the "
                               "model's");
        });
    }
    // After seq 0 the CPU holds tag 0x1000 in slot 0, its set's pointer is at
    // way 1, and region slot 0 is granted.
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.at(0).bypass = BypassState::None; },
                    "region slot 0 bypass: rtl none model granted", grant_config, grant);
    expect_mismatch(0, [](Fake& f) { f.snap.bypass_tables.at(0).slots.at(0).valid = false; },
                    "bypass table 0 slot 0 valid: rtl 0 model 1", grant_config, grant);
    expect_mismatch(0, [](Fake& f) { f.snap.bypass_tables.at(0).slots.at(0).base = 0x2000; },
                    "bypass table 0 slot 0 base: rtl 0x2000 model 0x1000", grant_config, grant);
    expect_mismatch(0, [](Fake& f) { f.snap.bypass_tables.at(1).slots.at(2).valid = true; },
                    "bypass table 1 slot 2 valid: rtl 1 model 0", grant_config, grant);
    expect_mismatch(0, [](Fake& f) { f.snap.bypass_tables.at(0).replacement.next_way[0] = 0; },
                    "bypass table 0 set 0 pointer: rtl 0 model 1", grant_config, grant);
    expect_mismatch(0, [](Fake& f) { f.snap.bypass_tables.at(1).slots.pop_back(); },
                    "bypass table 1 slot 3 not reported", grant_config, grant);
    // Stale bases of invalid slots are allowed.
    {
        Session s(grant_config, grant);
        auto f = s.next();
        f.snap.bypass_tables.at(1).slots.at(0).base = 0x4000;
        check(s.submit(f) == 0, err());
    }
    {
        Session s(grant_config, grant);
        expect_fail(dgc_bypass_tag(2, 0, 0, 0, 0), "bypass table 2 slot 0 out of range");
    }
    {
        Session s(grant_config, grant);
        expect_fail(dgc_bypass_tag(0, 4, 0, 0, 0), "bypass table 0 slot 4 out of range");
    }
    {
        Session s(grant_config, grant);
        expect_fail(dgc_bypass_tag(0, 0, 2, 0, 0), "bypass table 0 slot 0: invalid valid 2 or m 0");
    }
    {
        Session s(grant_config, grant);
        expect_fail(dgc_bypass_tag(0, 0, 1, 0x1000, 2), "bypass table 0 slot 0: invalid valid 1 or m 2");
    }
    {
        Session s(grant_config, grant);
        CHECK(dgc_bypass_tag(0, 1, 0, 0, 0) == 0);
        expect_fail(dgc_bypass_tag(0, 1, 0, 0, 0), "bypass table 0 slot 1 reported twice");
    }
    {
        Session s(grant_config, grant);
        CHECK(dgc_bypass_replacement(1, 0, 0, 0) == 0);
        expect_fail(dgc_bypass_replacement(1, 0, 0, 0), "bypass table 1 set 0 replacement word 0 reported twice");
    }
    {
        Session s(plru_config, "workloads/tests/owner-bypass-tag-replacement-v1.trace");
        expect_fail(dgc_bypass_replacement(0, 0, 0, 2), "set at or above tree node 1");
    }
    // An owner bypass tag's M bit is always 0, so a reported 1 is a mismatch.
    expect_mismatch(0, [](Fake& f) { f.snap.bypass_tables.at(0).slots.at(0).m = true; },
                    "bypass table 0 slot 0 m: rtl 1 model 0", grant_config, grant);
    // Without the bypass there is no table to report, also in dual mode.
    const std::string off = "with the owner bypass and region buffer off";
    {
        Session s("configs/dual/dual-default.yml", "workloads/tests/dual-private-v1.trace");
        expect_fail(dgc_bypass_tag(0, 0, 0, 0, 0), "bypass tag reported " + off);
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_bypass_replacement(0, 0, 0, 0), "bypass replacement reported " + off);
    }
    // Inactive in line mode: a line config with a nonzero table has none.
    {
        auto text = read_file(handoff_config);
        text.replace(text.find("owner_bypass_entries: 0"), 23, "owner_bypass_entries: 4");
        Session s(write_file("line-bypass.yml", text), handoff_trace);
        CHECK(s.model.snapshot().bypass_tables.empty());
        expect_fail(dgc_bypass_tag(0, 0, 0, 0, 0), "bypass tag reported " + off);
    }
}

// Coarse region mode's region buffer (0011): the same tables as the owner
// bypass, each tag with its M permission bit, compared when valid. The traces
// are two hand-counted buffer traces on their replay_test configs
// (workloads/tests/README.md, Region buffer): M tags (region-exclusive) and a
// ProbeS downgrade (region-default).
void buffer_tables() {
    const auto config = [](const std::string& base, const std::string& name,
                           const std::vector<std::pair<std::string, std::string>>& fields) {
        auto text = read_file(base);
        for (const auto& field : fields) {
            const auto begin = text.find("\n" + field.first + ": ") + 1;
            text.replace(begin, text.find('\n', begin) - begin, field.first + ": " + field.second);
        }
        return write_file(name, text);
    };
    const std::vector<std::pair<std::string, std::string>> table{{"owner_bypass_entries", "4"},
                                                                 {"owner_bypass_ways", "4"}};
    const auto exclusive = config("configs/region/region-exclusive.yml", "buffer-exclusive.yml", table);
    const auto plain = config("configs/region/region-default.yml", "buffer-default.yml", table);
    const std::string s_read = "workloads/tests/region-buffer-s-read-v1.trace";
    const std::string probe_s = "workloads/tests/region-buffer-probe-s-v1.trace";
    for (const auto& item : std::vector<std::pair<std::string, std::string>>{{exclusive, s_read}, {plain, probe_s}}) {
        Session s(item.first, item.second);
        CHECK(s.model.snapshot().bypass_tables.size() == 2);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/buffer-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
    }
    // After seq 0 on region-exclusive the CPU holds M tag 0x1000 in slot 0: a
    // flipped M bit fails naming the slot.
    expect_mismatch(0, [](Fake& f) {
        auto& slot = f.snap.bypass_tables.at(0).slots.at(0);
        CHECK(slot.valid && slot.m);
        slot.m = false;
    }, "bypass table 0 slot 0 m: rtl 0 model 1", exclusive, s_read);
    // An invalid slot's M bit is not compared.
    {
        Session s(exclusive, s_read);
        auto f = s.next();
        CHECK(!f.snap.bypass_tables.at(1).slots.at(0).valid);
        f.snap.bypass_tables.at(1).slots.at(0).m = true;
        check(s.submit(f) == 0, err());
    }
    // Inactive with sectored entries: a table configured there has nothing to report.
    {
        const auto sectored = config("configs/region/region-default.yml", "buffer-sectored.yml",
                                     {{"owner_bypass_entries", "4"}, {"owner_bypass_ways", "4"},
                                      {"region_entry", "sectored"}});
        Session s(sectored, s_read);
        CHECK(s.model.snapshot().bypass_tables.empty());
        expect_fail(dgc_bypass_tag(0, 0, 0, 0, 0), "bypass tag reported with the owner bypass and region buffer off");
    }
}

// The owner bypass's probe filters A and C (0012), on the replay_test configs
// of their hand-counted traces (workloads/tests/README.md, Probe filters). The
// resync adds no stable state, but the ProbeDone that answers a revoke probe
// carries an R-bit held mask in its header: at R = 16, 12 bytes against 10, so
// the derived bytes depend on the held masks the adapter takes from the model.
void filters() {
    const auto config = [](const std::string& base, const std::string& name,
                           const std::vector<std::pair<std::string, std::string>>& fields) {
        auto text = read_file(base);
        for (const auto& field : fields) {
            const auto begin = text.find("\n" + field.first + ": ") + 1;
            text.replace(begin, text.find('\n', begin) - begin, field.first + ": " + field.second);
        }
        return write_file(name, text);
    };
    const auto held16 = config("configs/dual/dual-default.yml", "resync-r16.yml",
                               {{"owner_bypass_entries", "4"}, {"owner_bypass_ways", "4"}, {"region_lines", "16"},
                                {"bypass_resync", "held_mask"}});
    const std::string held = "workloads/tests/probe-filter-resync-held-v1.trace";
    {
        Session s(held16, held);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/filter-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, held + ": " + err());
    }
    // Seq 3's ProbeDone carries the held mask: fewer ProbeDone messages of its
    // cause than the model's held masks fails.
    expect_mismatch(3, [](Fake& f) {
        f.v4.traffic_by_opcode[static_cast<std::size_t>(Opcode::ProbeDone)]
                              [static_cast<std::size_t>(Cause::Coherence)].messages = 0;
    }, "counter traffic_by_opcode.ProbeDone.coherence.messages 0 is below the model's 1 held masks", held16, held);

    // The recently-split filter is stable state: its bits and count are
    // compared every record, so a wrong insert, clear or hash fails at its own
    // record. split-filter at period 6: seq 2's Commit inserts region 1
    // (buckets 0 and 7), and seq 7's Commit, the sixth, clears.
    const auto split6 = config("configs/dual/dual-small-e.yml", "split6.yml",
                               {{"owner_bypass_entries", "4"}, {"owner_bypass_ways", "4"},
                                {"directory_line_entries", "1"}, {"directory_line_ways", "1"},
                                {"split_filter_bits", "8"}, {"split_filter_period", "6"}});
    const std::string split = "workloads/tests/probe-filter-split-filter-v1.trace";
    {
        Session s(split6, split);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/filter-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, split + ": " + err());
    }
    expect_mismatch(2, [](Fake& f) {
        CHECK(f.snap.split_filter.at(7));
        f.snap.split_filter.at(7) = false;
    }, "split filter word 0: rtl 0x1 model 0x81", split6, split);
    expect_mismatch(7, [](Fake& f) {
        CHECK(f.snap.split_filter_commits == 0);
        f.snap.split_filter_commits = 6;
    }, "split filter count: rtl 6 model 0", split6, split);
    {
        Session s(split6, split);
        CHECK(dgc_split_filter(0, 0) == 0);
        expect_fail(dgc_split_filter(0, 0), "split filter word 0 reported twice");
    }
    {
        Session s(split6, split);
        expect_fail(dgc_split_filter(1, 0), "split filter word 1 out of range");
    }
    {
        Session s(split6, split);
        expect_fail(dgc_split_filter(0, 0x100), "split filter word 0: bits 0x100 set at or above bit 8");
    }
    // With the filter off, here the resync alone, there is nothing to report.
    {
        Session s(held16, held);
        expect_fail(dgc_split_filter(0, 0), "split filter reported with the recently-split filter off");
    }
    {
        Session s(held16, held);
        expect_fail(dgc_split_filter_count(0), "split filter count reported with the recently-split filter off");
    }
}

// The non-inclusive filter's counters are stable state, compared every record:
// hide-search on L1 (line-evict.yml with one line entry, four 2-bit counters),
// whose seq 2 hides X's two copies into counter 0.
void non_inclusive_counters() {
    auto text = read_file("configs/line/line-evict.yml");
    for (const auto& field : std::vector<std::pair<std::string, std::string>>{
             {"directory_line_entries", "1"}, {"directory_line_ways", "1"},
             {"hidden_filter_buckets", "4"}, {"hidden_filter_counter_bits", "2"}}) {
        const auto begin = text.find("\n" + field.first + ": ") + 1;
        text.replace(begin, text.find('\n', begin) - begin, field.first + ": " + field.second);
    }
    const auto l1 = write_file("hidden-l1.yml", text);
    const std::string trace = "workloads/tests/non-inclusive-hide-search-v1.trace";
    {
        Session s(l1, trace);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/hidden-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, trace + ": " + err());
    }
    expect_mismatch(2, [](Fake& f) {
        CHECK(f.snap.hidden_counters.at(0) == 2);
        f.snap.hidden_counters.at(0) = 3;
    }, "hidden counter 0: rtl 3 model 2", l1, trace);
    {
        Session s(l1, trace);
        auto f = s.next();
        f.skip_hidden_counter = 1;
        expect_fail(s.submit(f), "seq 0 hidden counter 1 not reported");
    }
    {
        Session s(l1, trace);
        CHECK(dgc_hidden_counter(0, 0) == 0);
        expect_fail(dgc_hidden_counter(0, 0), "hidden counter 0 reported twice");
    }
    {
        Session s(l1, trace);
        expect_fail(dgc_hidden_counter(4, 0), "hidden counter 4 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_hidden_counter(0, 0), "hidden counter reported with the non-inclusive filter off");
    }
}

// The shared pool (0009): both entry types have the pool's P slots, and its one
// replacement state per set is reported as the directory table's. The traces
// are the in-scope hand-counted pool traces, on their replay_test configs.
void pool() {
    const auto config = [](std::uint64_t entries, std::uint64_t ways, bool plru) {
        auto text = read_file("configs/dual/dual-default.yml");
        const auto set = [&text](const std::string& key, const std::string& value) {
            const auto begin = text.find("\n" + key + ": ") + 1;
            text.replace(begin, text.find('\n', begin) - begin, key + ": " + value);
        };
        set("dual_pool_entries", std::to_string(entries));
        set("dual_pool_ways", std::to_string(ways));
        if (plru) set("replacement", "tree_plru");
        return write_file("pool" + std::to_string(entries) + "w" + std::to_string(ways) + (plru ? "-plru" : "") +
                              ".yml",
                          text);
    };
    const auto pool8 = config(8, 8, false);
    const auto trace = [](const std::string& name) {
        return "workloads/tests/dual-variant-pool-" + name + "-v1.trace";
    };
    const std::vector<std::pair<std::string, std::string>> cases{
        {pool8, trace("regions")}, {pool8, trace("lines")}, {config(4, 4, false), trace("skip")},
        {config(4, 4, true), trace("skip")}, {config(4, 4, false), trace("cross-type")},
        {config(8, 2, false), trace("sets")}, {config(8, 2, true), trace("sets-plru")}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        CHECK(s.model.snapshot().directory.size() == s.cfg.dual_pool_entries);
        CHECK(s.model.snapshot().dual_regions.size() == s.cfg.dual_pool_entries);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/pool-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
    }
    // After seq 0 the CPU's region entry holds pool slot 0 and the pointer of
    // the pool's one set is at way 1.
    const auto regions = trace("regions");
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(0).valid = true; },
                    "directory slot 0 valid: rtl 1 model 0", pool8, regions);
    expect_mismatch(0, [](Fake& f) { f.snap.directory_replacement.next_way[0] = 0; },
                    "directory set 0 pointer: rtl 0 model 1", pool8, regions);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.pop_back(); }, "directory slot 7 not reported", pool8,
                    regions);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.pop_back(); }, "region slot 7 not reported", pool8,
                    regions);
    {
        Session s(pool8, regions);
        expect_fail(dgc_region_replacement(0, 0, 0), "region replacement reported with the shared pool");
    }
    {
        Session s(pool8, regions);
        expect_fail(dgc_dir_entry(8, 0, 0, 0, 0), "directory slot 8 out of range");
    }
}

// The fake RTL is a second model with the same config, so the adapter's
// comparison also covers GrantM for a GetS and the result's read_grant field.
void exclusive() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"configs/line/line-exclusive.yml", "workloads/tests/exclusive-private-v1.trace"},
        {"configs/line/line-exclusive.yml", "workloads/tests/exclusive-read-write-read-v1.trace"},
        {"configs/region/region-exclusive.yml", "workloads/tests/exclusive-region-collateral-v1.trace"},
        {"configs/dual/dual-exclusive.yml", "workloads/tests/exclusive-dual-split-v1.trace"}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        unsigned long long grant = 0;
        check(dgc_config_field("read_grant", &grant) == 0 && grant == 1, "read_grant field: " + err());
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/exclusive-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
        CHECK(read_file(path).find("\"read_grant\": \"exclusive\"") != std::string::npos);
    }
}

// Direct forwarding. forward-v1: seq 1 is a GetM forwarded from cache 0 to cache
// 1 (dirty), seq 2 a GetS forwarded back (clean) and also written to memory.
void forward() {
    const std::string forward_trace = "workloads/tests/forward-v1.trace";
    const std::string line_forward = "configs/line/line-forward.yml";
    const std::vector<std::pair<std::string, std::string>> cases{
        {line_forward, forward_trace},
        {"configs/region/region-forward.yml", forward_trace},
        {"configs/dual/dual-forward.yml", forward_trace},
        {line_forward, "workloads/tests/forward-scope-v1.trace"},
        {"configs/region/region-forward.yml", "workloads/tests/forward-scope-v1.trace"},
        {"configs/dual/dual-forward.yml", "workloads/tests/forward-scope-v1.trace"},
        {"configs/region/region-forward.yml", "workloads/tests/region-getm-fwd-v1.trace"},
        {"configs/region/region-forward.yml", "workloads/tests/region-fwd-above-v1.trace"}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        unsigned long long transfer = 0;
        check(dgc_config_field("dirty_transfer", &transfer) == 0 && transfer == 1,
              "dirty_transfer field: " + err());
        s.run_all();
        CHECK(s.metrics.v4_counters().forwarded_lines != 0);
        const auto path = env("DGC_DPI_TEST_DIR") + "/forward-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
        CHECK(read_file(path).find("\"dirty_transfer\": \"forward\"") != std::string::npos);
    }
    // Four agents with the exclusive read grant: seq 1 probes agent 3's clean M
    // copy, which is not forwarded; seq 4 forwards agent 2's dirty line to agent 3.
    auto text = read_file("configs/line/line-sets-a4.yml");
    for (const auto& edit : std::vector<std::pair<std::string, std::string>>{
             {"read_grant: shared", "read_grant: exclusive"}, {"dirty_transfer: memory", "dirty_transfer: forward"}})
        text.replace(text.find(edit.first), edit.first.size(), edit.second);
    const auto a4 = write_file("forward-a4.yml", text);
    const std::string sharers = "workloads/tests/three-sharers-v1.trace";
    {
        Session s(a4, sharers);
        for (int seq = 0; seq < 4; ++seq) {
            const auto f = s.next();
            CHECK(f.forwards.empty());
            check(s.submit(f) == 0, err());
        }
        const auto f = s.next();
        CHECK((f.forwards == decltype(f.forwards){{2u, 3u, 0x1000u, 0u}}));
        check(s.submit(f) == 0, err());
    }
    expect_mismatch(4, [](Fake& f) { std::get<1>(f.forwards.at(0)) = 1; },
                    "FwdData 0: rtl cache 2 to cache 1 line 0x1000 clean model cache 2 to cache 3 line 0x1000 clean",
                    a4, sharers);

    // A missing, extra, misdirected or wrongly flagged FwdData.
    const std::string getm = "cache 0 to cache 1 line 0x1000 dirty";
    expect_mismatch(1, [](Fake& f) { f.forwards.clear(); }, "FwdData 0: rtl none model " + getm,
                    line_forward, forward_trace);
    expect_mismatch(1, [](Fake& f) { f.forwards.push_back(f.forwards.at(0)); },
                    "FwdData 1: rtl " + getm + " model none", line_forward, forward_trace);
    expect_mismatch(1, [](Fake& f) { std::get<3>(f.forwards.at(0)) = 0; },
                    "FwdData 0: rtl cache 0 to cache 1 line 0x1000 clean model " + getm, line_forward,
                    forward_trace);
    expect_mismatch(2, [](Fake& f) { std::get<3>(f.forwards.at(0)) = 1; },
                    "FwdData 0: rtl cache 1 to cache 0 line 0x1000 dirty model cache 1 to cache 0 line 0x1000 clean",
                    line_forward, forward_trace);
    expect_mismatch(1, [](Fake& f) { std::swap(std::get<0>(f.forwards.at(0)), std::get<1>(f.forwards.at(0))); },
                    "FwdData 0: rtl cache 1 to cache 0 line 0x1000 dirty model " + getm, line_forward,
                    forward_trace);
    expect_mismatch(1, [](Fake& f) { std::get<2>(f.forwards.at(0)) = 0x1040; },
                    "FwdData 0: rtl cache 0 to cache 1 line 0x1040 dirty model " + getm, line_forward,
                    forward_trace);
    // A memory configuration never forwards.
    expect_mismatch(3, [](Fake& f) { f.forwards.emplace_back(0, 1, 0x1000, 0); },
                    "FwdData 0: rtl cache 0 to cache 1 line 0x1000 clean model none");
    // Its counter and its message count are compared like the others.
    expect_mismatch(1, [](Fake& f) { f.v4.forwarded_lines = 0; }, "counter forwarded_lines: rtl 0 model 1",
                    line_forward, forward_trace);
    expect_mismatch(1, [](Fake& f) {
        f.v4.traffic_by_opcode[static_cast<std::size_t>(Opcode::FwdData)][0].messages = 0;
    }, "counter traffic_by_opcode.FwdData.coherence.messages: rtl 0 model 1", line_forward, forward_trace);

    Session s(line_forward, forward_trace);
    expect_fail(dgc_fwd_data(2, 0, 0x1000, 0), "FwdData from agent 2 to agent 0 out of range");
    {
        Session again(line_forward, forward_trace);
        expect_fail(dgc_fwd_data(0, 2, 0x1000, 0), "FwdData from agent 0 to agent 2 out of range");
    }
    {
        Session again(line_forward, forward_trace);
        expect_fail(dgc_fwd_data(1, 1, 0x1000, 0), "FwdData from agent 1 to agent 1 out of range");
    }
    {
        Session again(line_forward, forward_trace);
        expect_fail(dgc_fwd_data(0, 1, 0x1001, 0), "FwdData line 0x1001 is not an aligned line address in memory");
    }
    {
        Session again(line_forward, forward_trace);
        expect_fail(dgc_fwd_data(0, 1, 0x1000, 2), "FwdData dirty 2 is not 0 or 1");
    }
}

// Upgrades without data. upgrade-v1: seq 3 is an Upgrade in every mode, and
// in line mode seq 4 is one with no other sharer; neither GrantM carries data.
void upgrade() {
    const std::string upgrade_trace = "workloads/tests/upgrade-v1.trace";
    const std::string line_permission = "configs/line/line-permission.yml";
    for (const std::string config : {line_permission, std::string("configs/region/region-permission.yml"),
                                     std::string("configs/dual/dual-permission.yml")}) {
        Session s(config, upgrade_trace);
        unsigned long long grant = 0;
        check(dgc_config_field("upgrade_grant", &grant) == 0 && grant == 1, "upgrade_grant field: " + err());
        s.run_all();
        CHECK(s.metrics.v4_counters().permission_only_grants != 0);
        const auto path = env("DGC_DPI_TEST_DIR") + "/upgrade-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, config + ": " + err());
        CHECK(read_file(path).find("\"upgrade_grant\": \"permission\"") != std::string::npos);
    }
    // Both options at once: forward-v1 forwards, and upgrade-v1 upgrades and
    // forwards seq 5's read of the CPU's dirty line.
    auto text = read_file("configs/default.yml");
    for (const auto& edit : std::vector<std::pair<std::string, std::string>>{
             {"dirty_transfer: memory", "dirty_transfer: forward"},
             {"upgrade_grant: data", "upgrade_grant: permission"}})
        text.replace(text.find(edit.first), edit.first.size(), edit.second);
    const auto both = write_file("forward-permission.yml", text);
    for (const auto& trace : {std::string("workloads/tests/forward-v1.trace"), upgrade_trace}) {
        Session s(both, trace);
        s.run_all();
        CHECK(s.metrics.v4_counters().forwarded_lines != 0);
    }

    // The count of grants without data is compared, and the byte rule takes
    // GrantM's payload from it, so it cannot exceed the GrantM messages.
    expect_mismatch(3, [](Fake& f) { f.v4.permission_only_grants = 0; },
                    "counter permission_only_grants: rtl 0 model 1", line_permission, upgrade_trace);
    expect_mismatch(3, [](Fake& f) { f.v4.permission_only_grants = 2; },
                    "counter permission_only_grants 2 exceeds traffic_by_opcode.GrantM.coherence.messages 1",
                    line_permission, upgrade_trace);
    expect_mismatch(4, [](Fake& f) {
        f.v4.traffic_by_opcode[static_cast<std::size_t>(Opcode::Upgrade)][0].messages = 1;
    }, "counter traffic_by_opcode.Upgrade.coherence.messages: rtl 1 model 2", line_permission, upgrade_trace);
}

// Four agents (agents 0 and 1 CPUs, 2 and 3 accelerators). The sharers trace
// reads line 0x1000 by agents 3, 1 and 0, then agent 2 writes it: seq 3 sends
// ProbeI to caches 0, 1 and 3 in agent-ID order. Then range checks against
// agent_count and each role's cache size.
void agents() {
    const std::string sharers = "workloads/tests/three-sharers-v1.trace";
    for (const char* config : {"configs/line/line-a4.yml", "configs/region/region-a4.yml", "configs/dual/dual-a4.yml"}) {
        Session s(config, sharers);
        CHECK(s.cfg.agent_count == 4 && s.cfg.cpu_agents == 2);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/agents-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, std::string(config) + ": " + err());
        CHECK(read_file(path).find("\"agent_count\": 4") != std::string::npos);
    }
    // A 2-agent preset trace on a 4-agent config: agents 2 and 3 stay idle.
    std::istringstream list(env("DGC_DPI_TEST_TRACES"));
    std::string preset;
    CHECK(static_cast<bool>(list >> preset));
    Session twin("configs/line/line-a4.yml", preset);
    twin.run_all();

    const auto line_a4 = std::string("configs/line/line-a4.yml");
    expect_mismatch(3, [](Fake& f) {
        CHECK(f.probes.size() == 3 && std::get<0>(f.probes[2]) == 3);
        f.probes.pop_back();
    }, "probe 2: rtl none model ProbeI cache 3 line 0x1000", line_a4, sharers);
    expect_mismatch(3, [](Fake& f) { std::swap(f.probes.at(0), f.probes.at(1)); },
                    "probe 0: rtl ProbeI cache 1 line 0x1000 model ProbeI cache 0 line 0x1000", line_a4, sharers);
    expect_mismatch(0, [](Fake& f) { f.snap.caches[3].slots[7].state = CacheState::S; },
                    "cache 3 slot 7 state: rtl S model I", line_a4, sharers);
    expect_mismatch(2, [](Fake& f) { f.snap.directory[0].mask = 0xa; },
                    "directory slot 0 mask: rtl 0xa model 0xb", line_a4, sharers);

    const auto w = words(Bytes(64));
    {
        Session s(line_a4, sharers);
        expect_fail(dgc_cache_slot(4, 0, 0, 0, 0, w.data(), 64), "cache 4 slot 0 out of range");
    }
    {
        Session s(line_a4, sharers);
        expect_fail(dgc_cache_slot(3, 8, 0, 0, 0, w.data(), 64), "cache 3 slot 8 out of range");
    }
    {
        Session s(line_a4, sharers);
        expect_fail(dgc_cache_replacement(4, 0, 0, 0), "agent 4 out of range");
    }
    {
        Session s(line_a4, sharers);
        expect_fail(dgc_probe(4, 0x1000, 1, 0), "probe to agent 4 out of range");
    }
    {
        Session s(line_a4, sharers);
        CHECK(dgc_dir_entry(0, 1, 0x1000, 1, 0xf) == 0);
        expect_fail(dgc_dir_entry(1, 1, 0x1000, 1, 0x10), "mask 0x10");
    }
    {
        Session s("configs/dual/dual-a4.yml", sharers);
        CHECK(dgc_region_entry(0, 1, 0x1000, 3, 0) == 0);
        expect_fail(dgc_region_entry(1, 1, 0x1000, 4, 0), ", owner 4 or");
    }
    // Slots follow the role: with every agent a CPU, the inactive
    // accel_cache_lines (16) sizes no cache, so cache 3 has 8 slots.
    auto text = read_file(line_a4);
    text.replace(text.find("cpu_agents: 2"), 13, "cpu_agents: 4");
    text.replace(text.find("accel_cache_lines: 8"), 20, "accel_cache_lines: 16");
    const auto all_cpus = write_file("all-cpus.yml", text);
    {
        Session s(all_cpus, sharers);
        expect_fail(dgc_cache_slot(3, 8, 0, 0, 0, w.data(), 64), "cache 3 slot 8 out of range");
    }
    Session s(all_cpus, sharers);
    s.run_all();
}

// Set-associative caches and tables under both policies. The conflict traces
// fill a 2-way set (workloads/tests/README.md, "Conflict evictions in a 2-way
// set"); the *-sets-a4 configs have 2-set CPU caches, 4-set accelerator caches
// and 4-way trees. Then per-set mutations, completeness and range checks.
void sets() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"configs/line/line-sets-rr.yml", "workloads/tests/line-sets-conflict-v1.trace"},
        {"configs/line/line-sets-plru.yml", "workloads/tests/line-sets-conflict-v1.trace"},
        {"configs/region/region-sets-rr.yml", "workloads/tests/region-sets-conflict-v1.trace"},
        {"configs/region/region-sets-plru.yml", "workloads/tests/region-sets-conflict-v1.trace"},
        {"configs/dual/dual-sets-rr.yml", "workloads/tests/dual-sets-conflict-v1.trace"},
        {"configs/dual/dual-sets-plru.yml", "workloads/tests/dual-sets-conflict-v1.trace"},
        {"configs/line/line-sets-a4.yml", "workloads/tests/three-sharers-v1.trace"},
        {"configs/region/region-sets-a4.yml", "workloads/tests/three-sharers-v1.trace"},
        {"configs/dual/dual-sets-a4.yml", "workloads/tests/three-sharers-v1.trace"}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/sets-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.first + ": " + err());
    }
    // The tiny presets fill many sets, with replacement in every table.
    std::istringstream list(env("DGC_DPI_TEST_TRACES"));
    for (std::string trace; list >> trace;)
        for (const char* config : {"configs/line/line-sets-rr.yml", "configs/region/region-sets-plru.yml",
                                   "configs/dual/dual-sets-plru.yml", "configs/line/line-sets-a4.yml"}) {
            Session s(config, trace);
            s.run_all();
        }

    const std::string line_rr = "configs/line/line-sets-rr.yml", line_plru = "configs/line/line-sets-plru.yml";
    const std::string line_trace = "workloads/tests/line-sets-conflict-v1.trace";
    // Seq 0: the CPU reads A (line 64, cache set 0, line-table set 0) into way 0
    // of each, so both round_robin pointers of set 0 move to 1 and both trees of
    // set 0 point away from way 0 (node 0 set).
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].replacement.next_way[0] = 0; },
                    "cache 0 set 0 pointer: rtl 0 model 1", line_rr, line_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.caches[1].replacement.next_way[3] = 1; },
                    "cache 1 set 3 pointer: rtl 1 model 0", line_rr, line_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory_replacement.next_way[3] = 1; },
                    "directory set 3 pointer: rtl 1 model 0", line_rr, line_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].replacement.tree[0] = false; },
                    "cache 0 set 0 tree node 0: rtl 0 model 1", line_plru, line_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory_replacement.tree[3] = true; },
                    "directory set 3 tree node 0: rtl 1 model 0", line_plru, line_trace);
    // Dual: seq 0 allocates the CPU's region 16 in region-table set 0.
    expect_mismatch(0, [](Fake& f) { f.snap.dual_region_replacement.tree[1] = true; },
                    "region set 1 tree node 0: rtl 1 model 0", "configs/dual/dual-sets-plru.yml",
                    "workloads/tests/dual-sets-conflict-v1.trace");
    expect_mismatch(0, [](Fake& f) { f.snap.dual_region_replacement.next_way[0] = 0; },
                    "region set 0 pointer: rtl 0 model 1", "configs/dual/dual-sets-rr.yml",
                    "workloads/tests/dual-sets-conflict-v1.trace");
    // Four agents: seq 0 puts A in way 0 of accelerator cache 3's set 0. Its
    // 4-way tree then has node 0 and node 1 set, node 2 clear.
    const std::string sharers = "workloads/tests/three-sharers-v1.trace";
    expect_mismatch(0, [](Fake& f) { f.snap.caches[3].replacement.tree[2] = true; },
                    "cache 3 set 0 tree node 2: rtl 1 model 0", "configs/line/line-sets-a4.yml", sharers);
    expect_mismatch(0, [](Fake& f) { f.snap.caches[3].replacement.tree[1] = false; },
                    "cache 3 set 0 tree node 1: rtl 0 model 1", "configs/line/line-sets-a4.yml", sharers);

    // An unreported set: cache 1's last set (its slots are reported separately).
    {
        Session s(line_rr, line_trace);
        auto f = s.next();
        auto& slots = f.snap.caches[1].slots;
        const auto last = slots;
        slots.resize(6);
        CHECK(report(f, s.cfg) == 0);
        const auto w = words(Bytes(64));
        for (unsigned slot = 6; slot < 8; ++slot)
            CHECK(dgc_cache_slot(1, slot, static_cast<unsigned>(last[slot].state), last[slot].dirty, last[slot].line,
                                 w.data(), 64) == 0);
        expect_fail(dgc_complete(f.rec.seq, f.rdata), "seq 0 cache 1 set 3 replacement word 0 not reported");
    }
    // Ranges follow each cache's sets: CPU caches have 2 sets, accelerators 4.
    {
        Session s("configs/line/line-sets-a4.yml", sharers);
        CHECK(dgc_cache_replacement(3, 3, 0, 0) == 0);
        expect_fail(dgc_cache_replacement(0, 2, 0, 0), "cache 0 set 2 out of range");
    }
    {
        Session s(line_plru, line_trace);
        expect_fail(dgc_cache_replacement(0, 0, 1, 0), "cache 0 set 0 replacement word 1 out of range");
    }
    {
        Session s(line_plru, line_trace);
        expect_fail(dgc_cache_replacement(0, 0, 0, 2), "bits 0x2 set at or above tree node 1");
    }
    {
        Session s(line_rr, line_trace);
        expect_fail(dgc_dir_replacement(4, 0, 0), "directory set 4 out of range");
    }
    {
        Session s("configs/dual/dual-sets-rr.yml", "workloads/tests/dual-sets-conflict-v1.trace");
        expect_fail(dgc_region_replacement(2, 0, 0), "region set 2 out of range");
    }
    {
        Session s(line_rr, line_trace);
        CHECK(dgc_dir_replacement(1, 0, 0) == 0);
        expect_fail(dgc_dir_replacement(1, 0, 0), "directory set 1 replacement word 0 reported twice");
    }

    // One way per set under tree_plru: no tree bits, so the one word must be 0.
    auto text = read_file(line_plru);
    for (const auto& edit : {std::make_pair(std::string("cache_ways: 2"), std::string("cache_ways: 1")),
                             std::make_pair(std::string("directory_line_ways: 2"),
                                            std::string("directory_line_ways: 1"))})
        text.replace(text.find(edit.first), edit.first.size(), edit.second);
    const auto direct = write_file("direct-mapped.yml", text);
    {
        Session s(direct, line_trace);
        s.run_all();
    }
    {
        Session s(direct, line_trace);
        expect_fail(dgc_cache_replacement(0, 7, 0, 1), "bits 0x1 set at or above tree node 0");
    }
    // One 64-way set: 63 tree nodes in two words.
    text = read_file(handoff_config);
    for (const auto& edit : {std::make_pair(std::string("cpu_cache_lines: 8"), std::string("cpu_cache_lines: 64")),
                             std::make_pair(std::string("accel_cache_lines: 8"), std::string("accel_cache_lines: 64")),
                             std::make_pair(std::string("cache_ways: 8"), std::string("cache_ways: 64")),
                             std::make_pair(std::string("replacement: round_robin"),
                                            std::string("replacement: tree_plru"))})
        text.replace(text.find(edit.first), edit.first.size(), edit.second);
    const auto wide = write_file("plru-64.yml", text);
    {
        Session s(wide, handoff_trace);
        s.run_all();
    }
    expect_mismatch(0, [](Fake& f) { f.snap.caches[1].replacement.tree[40] = true; },
                    "cache 1 set 0 tree node 40: rtl 1 model 0", wide, handoff_trace);
    {
        Session s(wide, handoff_trace);
        CHECK(dgc_cache_replacement(0, 0, 1, 0x7fffffff) == 0);
        expect_fail(dgc_cache_replacement(1, 0, 1, 0x80000000), "bits 0x80000000 set at or above tree node 63");
    }
    {
        Session s(wide, handoff_trace);
        expect_fail(dgc_cache_replacement(0, 0, 2, 0), "cache 0 set 0 replacement word 2 out of range");
    }
}

void probe_scope() {
    expect_mismatch(3, [](Fake& f) { std::get<3>(f.probes.at(0)) = 1; },
                    "probe 0 scope: rtl region model line");
    expect_mismatch(2, [](Fake& f) { std::get<3>(f.probes.at(0)) = 0; },
                    "probe 0 scope: rtl line model region", "configs/region/region-default.yml",
                    "workloads/tests/region-collateral-downgrade-v1.trace");
    // Sectored entries: a demand probe covers its target line, and only a
    // replacement probe the region (sectored-read-dirty-neighbor-v1 seq 2 sends
    // ProbeS(LINE 0x1000); sectored-entry-replacement-v1 seq 2 sends
    // ProbeI(REGION 0x1000) to caches 0 and 1).
    const auto sectored = [](const std::string& config) {
        auto text = read_file(config);
        const std::string coarse = "region_entry: coarse";
        text.replace(text.find(coarse), coarse.size(), "region_entry: sectored");
        return write_file("sectored-" + config.substr(config.rfind('/') + 1), text);
    };
    const auto sectored_default = sectored("configs/region/region-default.yml");
    const auto sectored_one_entry = sectored("configs/region/region-one-entry.yml");
    const std::string neighbor = "workloads/tests/sectored-read-dirty-neighbor-v1.trace";
    const std::string replacement = "workloads/tests/sectored-entry-replacement-v1.trace";
    {
        Session s(sectored_default, neighbor);
        while (s.i < 2) CHECK(s.submit(s.next()) == 0);
        const auto f = s.next();
        CHECK(f.probes.size() == 1 && f.probes[0] == std::make_tuple(0u, std::uint64_t{0x1000}, 0u, 0u));
        CHECK(s.submit(f) == 0);
        s.run_all();
    }
    {
        Session s(sectored_one_entry, replacement);
        while (s.i < 2) CHECK(s.submit(s.next()) == 0);
        const auto f = s.next();
        CHECK(f.probes.size() == 2);
        CHECK(f.probes[0] == std::make_tuple(0u, std::uint64_t{0x1000}, 1u, 1u));
        CHECK(f.probes[1] == std::make_tuple(1u, std::uint64_t{0x1000}, 1u, 1u));
        CHECK(s.submit(f) == 0);
        s.run_all();
    }
    expect_mismatch(2, [](Fake& f) { std::get<3>(f.probes.at(0)) = 1; },
                    "probe 0 scope: rtl region model line", sectored_default, neighbor);
    expect_mismatch(2, [](Fake& f) { std::get<3>(f.probes.at(1)) = 0; },
                    "probe 1 scope: rtl line model region", sectored_one_entry, replacement);
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_probe(0, 0x1000, 0, 2), "probe scope 2 is not 0 or 1");
    }
    {
        Session s("configs/region/region-default.yml", handoff_trace);
        expect_fail(dgc_probe(0, 0x1040, 0, 1), "probe base 0x1040 is not an aligned region address");
    }
}

void mutations() {
    // Test trace: seq 0 cache 0 slot 0 becomes M dirty 0x1000; seq 1 READ hit;
    // seq 3 ProbeS writes 0x1000 back; seq 4 makes the directory M for agent 1.
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].state = CacheState::S; },
                    "cache 0 slot 0 state: rtl S model M");
    // A missed ProbeI: the RTL keeps S where the model invalidated (seq 4).
    expect_mismatch(4, [](Fake& f) { f.snap.caches[0].slots[0].state = CacheState::S; },
                    "cache 0 slot 0 state: rtl S model I");
    // The highest-index slot and entry, so a short comparison loop is caught.
    expect_mismatch(0, [](Fake& f) { f.snap.caches[1].slots[7].state = CacheState::M; },
                    "cache 1 slot 7 state: rtl M model I");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[15].valid = true; },
                    "directory slot 15 valid: rtl 1 model 0");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[5].valid = true; }, "directory slot 5 valid: rtl 1 model 0");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[0].mask = 2; }, "directory slot 0 mask: rtl 0x2 model 0x1");
    // Counters are cumulative and compared at every record.
    expect_mismatch(3, [](Fake& f) { f.counters.dirty_writeback_lines.coherence += 1; },
                    "counter dirty_writeback_lines.coherence: rtl 2 model 1");
    expect_mismatch(0, [](Fake& f) { f.counters.cache_permission_misses = 1; },
                    "counter cache_permission_misses: rtl 1 model 0");
    expect_mismatch(6, [](Fake& f) { f.counters.read_ops -= 1; }, "counter read_ops: rtl 2 model 3");
    // diagnostics_v4: the scalars, the software causes and the message counts.
    const auto traffic = [](Fake& f, Opcode op, Cause cause) -> std::uint64_t& {
        return f.v4.traffic_by_opcode[static_cast<std::size_t>(op)][static_cast<std::size_t>(cause)].messages;
    };
    expect_mismatch(0, [&](Fake& f) { ++traffic(f, Opcode::GetM, Cause::Coherence); },
                    "counter traffic_by_opcode.GetM.coherence.messages: rtl 2 model 1");
    // Seq 3's ProbeData under the wrong cause.
    expect_mismatch(3, [&](Fake& f) {
        --traffic(f, Opcode::ProbeData, Cause::Coherence);
        ++traffic(f, Opcode::ProbeData, Cause::DirectoryReplacement);
    }, "counter traffic_by_opcode.ProbeData.coherence.messages: rtl 0 model 1");
    expect_mismatch(0, [&](Fake& f) { ++traffic(f, Opcode::MemAck, Cause::Software); },
                    "counter traffic_by_opcode.MemAck.software.messages: rtl 1 model 0");
    expect_mismatch(0, [](Fake& f) { f.v4.empty_probe_targets = 1; }, "counter empty_probe_targets: rtl 1 model 0");
    expect_mismatch(0, [](Fake& f) { f.v4.invalidated_lines_software = 1; },
                    "counter invalidated_lines.software: rtl 1 model 0");
    expect_mismatch(0, [](Fake& f) { f.v4.forwarded_lines = 1; }, "counter forwarded_lines: rtl 1 model 0");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].dirty = false; }, "cache 0 slot 0 dirty");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[1].slots[3].dirty = true; }, "cache 1 slot 3 dirty");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].line = 0x1040; }, "cache 0 slot 0 line");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].data[0] ^= 1; },
                    "cache 0 slot 0 data byte 0: rtl 0x89 model 0x88");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].data[63] ^= 0x80; },
                    "cache 0 slot 0 data byte 63");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].replacement.next_way[0] = 2; },
                    "cache 0 set 0 pointer: rtl 2 model 1");
    expect_mismatch(3, [](Fake& f) { f.snap.caches[1].replacement.next_way[0] = 0; },
                    "cache 1 set 0 pointer: rtl 0 model 1");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[0].valid = false; }, "directory slot 0 valid");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[0].base = 0x2000; }, "directory slot 0 line");
    expect_mismatch(4, [](Fake& f) { f.snap.directory[0].state = DirectoryState::S; },
                    "directory slot 0 state: rtl S model M");
    expect_mismatch(3, [](Fake& f) { f.snap.directory[0].mask = 1; }, "directory slot 0 mask: rtl 0x1 model 0x3");
    expect_mismatch(0, [](Fake& f) { f.snap.directory_replacement.next_way[0] = 0; },
                    "directory set 0 pointer: rtl 0 model 1");
    expect_mismatch(3, [](Fake& f) { f.writes.at(0).second[5] ^= 1; }, "memory line 0x1000 data byte 5");
    expect_mismatch(3, [](Fake& f) { f.writes.at(0).second[63] ^= 1; }, "memory line 0x1000 data byte 63");
    expect_mismatch(3, [](Fake& f) { f.writes.clear(); }, "memory write 0: rtl none model line 0x1000");
    expect_mismatch(3, [](Fake& f) { f.writes.push_back(f.writes.at(0)); }, "memory write 1: rtl line 0x1000 model none");
    expect_mismatch(3, [](Fake& f) { f.writes.at(0).first = 0x1040; }, "memory write 0: rtl line 0x1040 model line 0x1000");
    expect_mismatch(0, [](Fake& f) { f.writes.emplace_back(0x2000, Bytes(64)); },
                    "memory write 0: rtl line 0x2000 model none");
    // Probes, in order: seq 3 ProbeS cache 0, seq 4 ProbeI cache 0.
    expect_mismatch(3, [](Fake& f) { f.probes.clear(); }, "probe 0: rtl none model ProbeS cache 0 line 0x1000");
    expect_mismatch(3, [](Fake& f) { f.probes.emplace_back(1, 0x1000, 0, 0); },
                    "probe 1: rtl ProbeS cache 1 line 0x1000 model none");
    expect_mismatch(0, [](Fake& f) { f.probes.emplace_back(1, 0x1000, 1, 0); },
                    "probe 0: rtl ProbeI cache 1 line 0x1000 model none");
    expect_mismatch(4, [](Fake& f) { std::get<2>(f.probes.at(0)) = 0; },
                    "probe 0: rtl ProbeS cache 0 line 0x1000 model ProbeI cache 0 line 0x1000");
    expect_mismatch(3, [](Fake& f) { std::get<1>(f.probes.at(0)) = 0x1040; },
                    "probe 0: rtl ProbeS cache 0 line 0x1040 model ProbeS cache 0 line 0x1000");
    // Eviction trace seq 3: the victim A is held by both caches, so ProbeI
    // goes to cache 0 and then cache 1 (the requester). Order is compared.
    expect_mismatch(3, [](Fake& f) {
        CHECK(f.probes.size() == 2);
        std::swap(f.probes[0], f.probes[1]);
    }, "probe 0: rtl ProbeI cache 1 line 0x1000 model ProbeI cache 0 line 0x1000", evict_config, evict_trace);
    expect_mismatch(1, [](Fake& f) { f.rdata ^= 1; }, "read data byte 0");
    expect_mismatch(1, [](Fake& f) { f.rdata ^= 1ULL << 63; }, "read data byte 7");
    expect_mismatch(2, [](Fake& f) { f.rdata = 1; }, "read data byte 0: rtl 0x1 model 0x0"); // HANDOFF

    // Narrow accesses: bytes above size, and any rdata on a WRITE, must be 0.
    const auto trace = write_file("narrow.trace", "DGTRACE 1\n0 0 WRITE 0x40 2 0xbeef -\n"
                                                  "1 0 READ 0x40 2 0xbeef -\n");
    expect_mismatch(0, [](Fake& f) { f.rdata = 0x100; }, "read data byte 1", handoff_config, trace);
    expect_mismatch(1, [](Fake& f) { f.rdata |= 1ULL << 16; }, "read data byte 2: rtl 0x1 model 0x0",
                    handoff_config, trace);
    {
        Session s(handoff_config, trace);
        unsigned seq, agent, op, has_value, peer;
        unsigned long long addr, size, value;
        CHECK(dgc_record(1, &seq, &agent, &op, &addr, &size, &value, &has_value, &peer) == 0);
        CHECK(seq == 1 && op == static_cast<unsigned>(Op::Read) && addr == 0x40 && size == 2);
        CHECK(value == 0xbeef && has_value == 1 && peer == 0);
    }
}

void dont_care() {
    // Stale tag and data in an invalid cache slot (cache 0 slot 0 is I after seq 4).
    expect_pass(4, [](Fake& f) {
        auto& slot = f.snap.caches[0].slots[0];
        CHECK(slot.state == CacheState::I);
        slot.line = 0x1000;
        slot.data = Bytes(64, 0xab);
    });
    // Stale line, state and mask in an invalid directory entry.
    expect_pass(0, [](Fake& f) {
        auto& e = f.snap.directory[5];
        CHECK(!e.valid);
        e.base = 0x3000;
        e.state = DirectoryState::M;
        e.mask = 1;
    });
}

void shared_counter_mismatches() {
    const std::vector<std::pair<std::string, std::uint64_t Counters::*>> fields{
        {"false_invalidated_lines", &Counters::false_invalidated_lines},
        {"collateral_downgraded_lines", &Counters::collateral_downgraded_lines},
        {"line_directory_evictions", &Counters::line_directory_evictions},
        {"region_directory_evictions", &Counters::region_directory_evictions},
        {"peak_line_entries_live", &Counters::peak_line_entries_live},
        {"peak_region_entries_live", &Counters::peak_region_entries_live},
        {"split_line_allocations", &Counters::split_line_allocations},
        {"split_owner_transfers", &Counters::split_owner_transfers}};
    for (const auto& field : fields)
        expect_mismatch(0, [&](Fake& f) { ++(f.counters.*field.second); }, "counter " + field.first);
}

void completeness() {
    // Report everything except one item, marked with 99 (line 99 for a slot).
    std::vector<std::pair<std::string, std::function<void(Fake&)>>> drops{
        {"cache 0 slot 0 not reported", [](Fake& f) { f.snap.caches[0].slots[0].line = 99; }},
        {"cache 1 slot 7 not reported", [](Fake& f) { f.snap.caches[1].slots[7].line = 99; }},
        {"cache 1 set 0 replacement word 0 not reported",
         [](Fake& f) { f.snap.caches[1].replacement.next_way[0] = 99; }},
        {"directory slot 15 not reported", [](Fake& f) { f.snap.directory[15].mask = 99; }},
        {"directory set 0 replacement word 0 not reported",
         [](Fake& f) { f.snap.directory_replacement.next_way[0] = 99; }},
        {"counter dirty_writeback_lines.directory_replacement not reported",
         [](Fake& f) { f.skip_counter = "dirty_writeback_lines.directory_replacement"; }}};
    for (const auto& name : counter_names)
        drops.push_back({"counter " + name + " not reported", [name](Fake& f) { f.skip_counter = name; }});
    for (const auto& d : drops) {
        Session s(handoff_config, handoff_trace);
        auto f = s.next();
        d.second(f);
        for (unsigned a = 0; a < 2; ++a) {
            for (unsigned sl = 0; sl < 8; ++sl) {
                const auto& slot = f.snap.caches[a].slots[sl];
                if (slot.line == 99) continue;
                const auto data = words(slot.data.empty() ? Bytes(64) : slot.data);
                CHECK(dgc_cache_slot(a, sl, static_cast<unsigned>(slot.state), slot.dirty, slot.line,
                                     data.data(), 64) == 0);
            }
            if (f.snap.caches[a].replacement.next_way[0] != 99)
                CHECK(dgc_cache_replacement(a, 0, 0, static_cast<unsigned>(f.snap.caches[a].replacement.next_way[0])) ==
                      0);
        }
        for (unsigned e = 0; e < 16; ++e) {
            const auto& entry = f.snap.directory[e];
            if (entry.mask != 99)
                CHECK(dgc_dir_entry(e, entry.valid, entry.base, static_cast<unsigned>(entry.state),
                                    entry.mask) == 0);
        }
        if (f.snap.directory_replacement.next_way[0] != 99)
            CHECK(dgc_dir_replacement(0, 0, static_cast<unsigned>(f.snap.directory_replacement.next_way[0])) == 0);
        for (const auto& name : counter_names)
            if (name != f.skip_counter) CHECK(dgc_counter(name.c_str(), counter(f, name)) == 0);
        expect_fail(dgc_complete(0, f.rdata), "seq 0 " + d.first);
    }
    // Duplicates fail at the second report.
    const auto w = words(Bytes(64));
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_cache_slot(0, 0, 0, 0, 0, w.data(), 64) == 0);
        expect_fail(dgc_cache_slot(0, 0, 0, 0, 0, w.data(), 64), "cache 0 slot 0 reported twice for seq 0");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_cache_replacement(1, 0, 0, 0) == 0);
        expect_fail(dgc_cache_replacement(1, 0, 0, 0), "cache 1 set 0 replacement word 0 reported twice");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_dir_entry(3, 0, 0, 0, 0) == 0);
        expect_fail(dgc_dir_entry(3, 0, 0, 0, 0), "directory slot 3 reported twice");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_dir_replacement(0, 0, 0) == 0);
        expect_fail(dgc_dir_replacement(0, 0, 0), "directory set 0 replacement word 0 reported twice");
    }
    // Reports are per record: after seq 0 completes, seq 1 needs its own.
    {
        Session s(handoff_config, handoff_trace);
        CHECK(s.submit(s.next()) == 0);
        expect_fail(dgc_complete(1, 0x1122334455667788ULL), "seq 1 cache 0 slot 0 not reported");
    }
}

void errors() {
    unsigned n = 0;
    unsigned long long v = 0;
    const auto w = words(Bytes(64));

    // Opening.
    expect_fail(dgc_open("configs/none.yml", handoff_trace.c_str(), &n), "configs/none.yml: cannot open");
    expect_fail(dgc_record(0, &n, &n, &n, &v, &v, &v, &n, &n), "configs/none.yml: cannot open"); // sticky
    expect_fail(dgc_open(handoff_trace.c_str(), handoff_trace.c_str(), &n), "configuration line");
    expect_fail(dgc_open(handoff_config.c_str(), handoff_config.c_str(), &n), handoff_config + ": ");
    auto text = read_file(handoff_config);
    {
        auto unsupported = text;
        unsupported.replace(unsupported.find("mode: line"), 10, "mode: software");
        const auto path = write_file("software.yml", unsupported);
        expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "mode: the RTL runs only");
        unsupported.replace(unsupported.find("mode: software"), 14, "mode: broadcast");
        const auto broadcast = write_file("broadcast.yml", unsupported);
        expect_fail(dgc_open(broadcast.c_str(), handoff_trace.c_str(), &n), "mode: the RTL runs only");
    }
    {
        // The region fill is model only, rejected in every mode it is valid in.
        for (const char* mode : {"mode: line", "mode: region", "mode: dual"}) {
            auto fill = text;
            fill.replace(fill.find("region_fill: none"), 17, "region_fill: region");
            fill.replace(fill.find("mode: line"), 10, mode);
            const auto path = write_file("fill.yml", fill);
            expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "region_fill: the RTL does not run");
        }
    }
    {
        // Untracked accelerators are model only, rejected in every mode they run in.
        for (const char* mode : {"mode: line", "mode: region", "mode: dual"})
            for (const std::string value : {"uncached", "self_invalidate"}) {
                auto untracked = text;
                untracked.replace(untracked.find("accel_coherence: tracked"), 24, "accel_coherence: " + value);
                untracked.replace(untracked.find("mode: line"), 10, mode);
                const auto path = write_file("untracked.yml", untracked);
                expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "accel_coherence: the RTL does not run");
            }
        // Tracked accelerators beside untracked ones need accel_coherence other
        // than tracked, so the same check rejects them.
        for (const char* name : {"line", "region", "dual"}) {
            const auto path = std::string("configs/accel/accel-mixed-") + name + ".yml";
            expect_fail(dgc_open(path.c_str(), "workloads/tests/accel-mixed-read-v1.trace", &n),
                        "accel_coherence: the RTL does not run");
        }
    }
    {
        // The skewed pool is model only, rejected in every mode, active (dual mode
        // with a tree_plru pool) or not.
        for (const char* mode : {"mode: line", "mode: region", "mode: dual"})
            for (const std::string value : {"skew", "skew_relocate"}) {
                auto skewed = text;
                skewed.replace(skewed.find("dual_pool_index: modulo"), 23, "dual_pool_index: " + value);
                skewed.replace(skewed.find("mode: line"), 10, mode);
                if (mode == std::string("mode: dual")) {
                    skewed.replace(skewed.find("replacement: round_robin"), 24, "replacement: tree_plru");
                    skewed.replace(skewed.find("dual_pool_entries: 0"), 20, "dual_pool_entries: 8");
                    skewed.replace(skewed.find("dual_pool_ways: 1"), 17, "dual_pool_ways: 2");
                }
                const auto path = write_file("skewed.yml", skewed);
                expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "dual_pool_index: the RTL does not run");
            }
    }
    {
        // The region victim choice is model only, rejected in every mode, here
        // where it is active: dual mode and sectored region entries.
        for (const char* mode : {"mode: dual", "mode: region"}) {
            auto choice = text;
            choice.replace(choice.find("region_victim_choice: replacement"), 33, "region_victim_choice: fewest_lines");
            choice.replace(choice.find("mode: line"), 10, mode);
            if (mode == std::string("mode: region"))
                choice.replace(choice.find("region_entry: coarse"), 20, "region_entry: sectored");
            const auto path = write_file("choice.yml", choice);
            expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "region_victim_choice: the RTL does not run");
        }
    }
    {
        // The bypassed-line filter, model only, is rejected naming the field,
        // here in dual mode with the owner bypass, where it is active.
        auto dual = text;
        dual.replace(dual.find("mode: line"), 10, "mode: dual");
        dual.replace(dual.find("owner_bypass_entries: 0"), 23, "owner_bypass_entries: 4");
        dual.replace(dual.find("owner_bypass_ways: 1"), 20, "owner_bypass_ways: 4");
        auto bloom = dual;
        bloom.replace(bloom.find("bypass_filter_bits: 0"), 21, "bypass_filter_bits: 8");
        const auto bloom_path = write_file("filter.yml", bloom);
        expect_fail(dgc_open(bloom_path.c_str(), handoff_trace.c_str(), &n), "bypass_filter_bits:");
        // The RTL runs the resync and the recently-split filter.
        auto resync = dual;
        resync.replace(resync.find("bypass_resync: none"), 19, "bypass_resync: held_mask");
        const auto path = write_file("resync.yml", resync);
        check(dgc_open(path.c_str(), handoff_trace.c_str(), &n) == 0, "resync: " + err());
        auto split = dual;
        split.replace(split.find("split_filter_bits: 0"), 20, "split_filter_bits: 8");
        const auto split_path = write_file("split.yml", split);
        check(dgc_open(split_path.c_str(), handoff_trace.c_str(), &n) == 0, "split: " + err());
    }
    {
        // The RTL runs the non-inclusive filter in line and dual mode, and
        // accepts it in region mode, where it is inactive.
        for (const char* mode : {"mode: line", "mode: dual", "mode: region"}) {
            auto hidden = text;
            hidden.replace(hidden.find("hidden_filter_buckets: 0"), 24, "hidden_filter_buckets: 4");
            hidden.replace(hidden.find("mode: line"), 10, mode);
            const auto path = write_file("hidden.yml", hidden);
            check(dgc_open(path.c_str(), handoff_trace.c_str(), &n) == 0, std::string(mode) + ": " + err());
        }
    }
    {
        // The RTL runs silent clean evictions.
        auto silent = text;
        const std::string notify = "clean_eviction: notify";
        silent.replace(silent.find(notify), notify.size(), "clean_eviction: silent");
        const auto path = write_file("silent.yml", silent);
        check(dgc_open(path.c_str(), handoff_trace.c_str(), &n) == 0, "silent: " + err());
    }
    {
        // The RTL runs the owner bypass.
        auto bypass = text;
        const std::string off = "owner_bypass_entries: 0";
        bypass.replace(bypass.find(off), off.size(), "owner_bypass_entries: 4");
        bypass.replace(bypass.find("owner_bypass_ways: 1"), 20, "owner_bypass_ways: 4");
        bypass.replace(bypass.find("mode: line"), 10, "mode: dual");
        const auto path = write_file("bypass.yml", bypass);
        check(dgc_open(path.c_str(), handoff_trace.c_str(), &n) == 0, "bypass: " + err());
        // And the region buffer: coarse region mode with the same table.
        bypass.replace(bypass.find("mode: dual"), 10, "mode: region");
        const auto buffer = write_file("buffer.yml", bypass);
        check(dgc_open(buffer.c_str(), handoff_trace.c_str(), &n) == 0, "buffer: " + err());
    }
    {
        // Range policies are model only, rejected in every mode they run in; a
        // trace's declarations under none open, and nothing reads them.
        const std::string ranges_trace = "workloads/tests/range-policy-mixed-v1.trace";
        for (const char* mode : {"mode: line", "mode: region", "mode: dual"}) {
            auto ranges = read_file("configs/ranges/ranges-line.yml");
            ranges.replace(ranges.find("mode: line"), 10, mode);
            const auto path = write_file("ranges.yml", ranges);
            expect_fail(dgc_open(path.c_str(), ranges_trace.c_str(), &n), "range_policy: the RTL does not run");
            ranges.replace(ranges.find("range_policy: trace"), 19, "range_policy: none");
            const auto none = write_file("ranges-none.yml", ranges);
            check(dgc_open(none.c_str(), ranges_trace.c_str(), &n) == 0 && n == 9,
                  std::string(mode) + " with none: " + err());
        }
    }
    {
        // Accelerator-owned regions are model only, rejected in every mode, active
        // (dual mode) or not; the role configs open nothing.
        for (const char* mode : {"mode: line", "mode: region", "mode: dual"}) {
            auto owner = text;
            owner.replace(owner.find("dual_region_owner: any"), 22, "dual_region_owner: accelerator");
            owner.replace(owner.find("mode: line"), 10, mode);
            const auto path = write_file("owner.yml", owner);
            expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "dual_region_owner: the RTL does not run");
        }
        expect_fail(dgc_open("configs/role/role-dual.yml", "workloads/tests/role-cpu-private-v1.trace", &n),
                    "dual_region_owner: the RTL does not run");
    }
    // Mode switching is model only (decision 0025 row 10), whatever mode it starts in.
    for (const char* config : {"configs/switch/switch-dirty.yml", "configs/switch/switch-dirty-dr.yml"})
        expect_fail(dgc_open(config, "workloads/tests/switch-dirty-v1.trace", &n),
                    "mode_switch_window: the RTL does not run");
    {
        // The RTL runs lazy merge.
        auto merge = text;
        merge.replace(merge.find("dual_merge: none"), 16, "dual_merge: lazy");
        merge.replace(merge.find("mode: line"), 10, "mode: dual");
        const auto path = write_file("merge.yml", merge);
        check(dgc_open(path.c_str(), handoff_trace.c_str(), &n) == 0, "merge: " + err());
    }
    expect_fail(dgc_open(nullptr, handoff_trace.c_str(), &n), "null argument");
    // A failed open leaves no run, and later calls repeat its error.
    expect_fail(dgc_open("", "", &n), "cannot open");
    expect_fail(dgc_complete(0, 0), "cannot open");

    // Out of order and out of range.
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_complete(1, 0), "expected seq 0, got 1");
        expect_fail(dgc_complete(0, 0), "expected seq 0, got 1"); // still the first error
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_record(7, &n, &n, &n, &v, &v, &v, &n, &n), "index 7 out of range; trace has 7");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_finish(0, 0, 0, "x.json"), "0 of 7 records complete");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_config_field("scheduling", &v), "unknown config field scheduling");
    }
    // Invalid reports.
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cache_slot(0, 0, 0, 0, 0, w.data(), 32), "nbytes 32 is not line_bytes 64");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cache_slot(2, 0, 0, 0, 0, w.data(), 64), "cache 2 slot 0 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cache_slot(0, 8, 0, 0, 0, w.data(), 64), "cache 0 slot 8 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cache_slot(0, 0, 3, 0, 0, w.data(), 64), "invalid state 3");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cache_slot(0, 0, 0, 2, 0, w.data(), 64), "or dirty 2");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_dir_entry(16, 0, 0, 0, 0), "directory slot 16 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_dir_entry(0, 1, 0x1000, 2, 4), "mask 0x4");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_mem_write(0x1001, w.data(), 64), "0x1001 is not an aligned line address");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_mem_write(0x10000, w.data(), 64), "0x10000 is not an aligned line address");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_probe(2, 0x1000, 0, 0), "probe to agent 2 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_probe(0, 0x1004, 0, 0), "probe line 0x1004 is not an aligned line address");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_probe(0, 0x1000, 2, 0), "probe invalidate 2 is not 0 or 1");
    }
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        expect_fail(dgc_probe(0, 0x1000, 0, 0), "all records are already complete");
    }
    // Counters and finishing.
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_counter("read_hits", 0), "unknown counter read_hits");
    }
    // Byte counts and link totals are derived from the message counts, never
    // reported, and the RTL sends no prefetch-cause or ReadNC to AckNC message.
    for (const char* derived : {"traffic_by_opcode.GetS.coherence.control_bytes",
                                "traffic_by_opcode.MemData.coherence.payload_bytes",
                                "traffic_by_link.cache_to_directory.messages",
                                "traffic_by_opcode.MemRead.prefetch.messages",
                                "traffic_by_opcode.ReadNC.coherence.messages"}) {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_counter(derived, 0), std::string("unknown counter ") + derived);
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_counter("read_ops", 3) == 0);
        expect_fail(dgc_counter("read_ops", 3), "counter read_ops reported twice");
    }
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        expect_fail(dgc_cache_replacement(0, 0, 0, 0), "all records are already complete");
    }
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        expect_fail(dgc_counter("read_ops", 3), "all records are already complete");
    }
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        expect_fail(dgc_mem_write(0x1000, w.data(), 64), "all records are already complete");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cache_replacement(2, 0, 0, 0), "agent 2 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        const auto wide = words(Bytes(128));
        expect_fail(dgc_cache_slot(0, 0, 0, 0, 0, wide.data(), 128), "nbytes 128 is not line_bytes 64");
    }
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        const auto bad = env("DGC_DPI_TEST_DIR") + "/no-such-dir/result.json";
        expect_fail(dgc_finish(0, 0, 0, bad.c_str()), "cannot write the result");
    }
    // A model failure comes back as a return code, labeled as the model's.
    {
        const auto trace = write_file("bad-read.trace", "DGTRACE 1\n0 0 READ 0x0 1 0x5 -\n");
        Session s(handoff_config, trace);
        Fake f;
        f.rec = s.recs[0];
        f.snap = s.model.snapshot(); // cold state; the model fails before comparing
        expect_fail(s.submit(f), "seq 0 model failure (not an RTL mismatch): scoreboard: seq 0 read expectation");
    }
    // dgc_open recovers from any failure.
    Session s(handoff_config, handoff_trace);
    s.run_all();
}

} // namespace

// Measured cycles: the rtl object gains the latency fields only when every
// record reports its edges, and the edges must follow the serial driver.
void cycles() {
    const auto dir = env("DGC_DPI_TEST_DIR");
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        check(dgc_finish(7, 900, 42, (dir + "/no-cycles.json").c_str()) == 0, err());
    }
    // Record i issues at edge 10i+1; WRITE READ HANDOFF READ WRITE HANDOFF READ.
    const std::uint64_t latency[] = {3, 5, 7, 2, 4, 6, 9};
    {
        Session s(handoff_config, handoff_trace);
        while (s.i < s.recs.size()) {
            const auto issue = 10 * s.i + 1;
            const auto f = s.next();
            CHECK(report(f, s.cfg) == 0);
            check(dgc_cycles(issue, issue + latency[f.rec.seq]) == 0, err());
            check(dgc_complete(f.rec.seq, f.rdata) == 0, err());
        }
        check(dgc_finish(7, 900, 42, (dir + "/cycles.json").c_str()) == 0, err());
    }
    // Gaps are 10 - latency of the record before; 36 latency + 33 gap = 69.
    auto expected = read_file(dir + "/no-cycles.json");
    expected.insert(expected.size() - std::string("\n  }\n}\n").size(),
                    ",\n    \"latency_cycles\": {\n"
                    "      \"read\": {\"count\": 3, \"sum\": 16, \"max\": 9},\n"
                    "      \"write\": {\"count\": 2, \"sum\": 7, \"max\": 4},\n"
                    "      \"handoff\": {\"count\": 2, \"sum\": 13, \"max\": 7}\n"
                    "    },\n"
                    "    \"trace_cycles\": 69,\n"
                    "    \"driver_gap_cycles\": {\"count\": 6, \"sum\": 33, \"max\": 8}");
    CHECK(read_file(dir + "/cycles.json") == expected);

    // One record: no gaps, so no driver_gap_cycles, and no types it lacks.
    {
        const auto trace = write_file("one-write.trace", "DGTRACE 1\n0 0 WRITE 0x1000 8 0x1 -\n");
        Session s(handoff_config, trace);
        const auto f = s.next();
        CHECK(report(f, s.cfg) == 0);
        check(dgc_cycles(4, 9) == 0, err());
        check(dgc_complete(0, f.rdata) == 0, err());
        check(dgc_finish(1, 1, 0, (dir + "/one-write.json").c_str()) == 0, err());
        const auto text = read_file(dir + "/one-write.json");
        CHECK(text.find(",\n    \"latency_cycles\": {\n      \"write\": {\"count\": 1, \"sum\": 5, \"max\": 5}\n"
                        "    },\n    \"trace_cycles\": 5\n  }\n}\n") != std::string::npos);
        CHECK(text.find("driver_gap_cycles") == std::string::npos);
    }

    const auto submit_with = [](Session& s, std::uint64_t issue, std::uint64_t completion) {
        const auto f = s.next();
        CHECK(report(f, s.cfg) == 0);
        const int rc = dgc_cycles(issue, completion);
        return rc ? rc : dgc_complete(f.rec.seq, f.rdata);
    };
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_cycles(5, 5), "seq 0 completion edge 5 is not after issue edge 5");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(submit_with(s, 1, 6) == 0);
        expect_fail(dgc_cycles(6, 9), "seq 1 issue edge 6 is not after the previous completion edge 6");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_cycles(1, 2) == 0);
        expect_fail(dgc_cycles(1, 2), "cycles reported twice for seq 0");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(submit_with(s, 1, 6) == 0);
        expect_fail(s.submit(s.next()), "seq 1 cycles not reported, but reported for earlier records");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(s.submit(s.next()) == 0);
        expect_fail(submit_with(s, 10, 16), "seq 1 cycles reported, but not for earlier records");
    }
}

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"handoff", handoff}, {"presets", presets}, {"region", region}, {"dual", dual}, {"pool", pool},
        {"bypass", bypass}, {"region-buffer", buffer_tables}, {"filters", filters},
        {"non-inclusive", non_inclusive_counters}, {"exclusive", exclusive},
        {"forward", forward}, {"upgrade", upgrade}, {"agents", agents}, {"sets", sets}, {"probe-scope", probe_scope},
        {"mutations", mutations}, {"dont-care", dont_care}, {"shared-counters", shared_counter_mismatches},
        {"completeness", completeness}, {"errors", errors}, {"cycles", cycles}};
    unsigned ran = 0;
    for (const auto& test : tests) {
        if (argc == 2 && test.first != argv[1]) continue;
        try { test.second(); }
        catch (const std::exception& error) {
            std::cerr << test.first << ": FAIL: " << error.what() << '\n';
            return 1;
        }
        ++ran;
        std::cout << test.first << ": PASS\n";
    }
    if (argc > 2 || ran == 0) { std::cerr << "invalid test selection\n"; return 1; }
    std::cout << "dpi tests: PASS (" << ran << " groups, " << checks << " checks)\n";
}
