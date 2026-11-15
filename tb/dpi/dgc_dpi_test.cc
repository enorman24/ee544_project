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
const std::string evict_config = "configs/line-evict.yml";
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
    Counters counters;        // cumulative through rec
    std::string skip_counter; // not reported, for completeness tests
};

std::uint64_t counter(const Counters& c, const std::string& name);
extern const std::vector<std::string> counter_names;

int report(const Fake& f, const Config& c) {
    for (std::uint32_t a = 0; a < agent_count; ++a) {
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
        if (const int rc = dgc_cache_pointer(a, static_cast<unsigned>(cache.next_slot))) return rc;
    }
    for (std::size_t s = 0; s < f.snap.directory.size(); ++s) {
        const auto& e = f.snap.directory[s];
        if (const int rc = dgc_dir_entry(static_cast<unsigned>(s), e.valid, e.base,
                                         static_cast<unsigned>(e.state), e.mask))
            return rc;
    }
    if (const int rc = dgc_dir_pointer(static_cast<unsigned>(f.snap.directory_next_slot))) return rc;
    for (std::size_t s = 0; s < f.snap.dual_regions.size(); ++s) {
        const auto& e = f.snap.dual_regions[s];
        if (const int rc = dgc_region_entry(static_cast<unsigned>(s), e.valid, e.base, e.owner)) return rc;
        for (std::size_t word = 0; word * 32 < e.presence.size(); ++word) {
            unsigned bits = 0;
            for (std::size_t i = 0; i < 32 && word * 32 + i < e.presence.size(); ++i)
                bits |= unsigned{e.presence[word * 32 + i]} << i;
            if (const int rc = dgc_region_presence(static_cast<unsigned>(s), static_cast<unsigned>(word), bits))
                return rc;
        }
    }
    if (!f.snap.dual_regions.empty())
        if (const int rc = dgc_region_pointer(static_cast<unsigned>(f.snap.dual_region_next_slot))) return rc;
    for (const auto& name : counter_names)
        if (name != f.skip_counter)
            if (const int rc = dgc_counter(name.c_str(), counter(f.counters, name))) return rc;
    for (const auto& w : f.writes) {
        const auto data = words(w.second);
        if (const int rc = dgc_mem_write(w.first, data.data(), static_cast<unsigned>(w.second.size())))
            return rc;
    }
    for (const auto& p : f.probes)
        if (const int rc = dgc_probe(std::get<0>(p), std::get<1>(p), std::get<2>(p), std::get<3>(p))) return rc;
    return 0;
}

const std::vector<std::string> counter_names = [] {
    std::vector<std::string> names;
    for (const auto& item : counter_values(Counters{})) names.push_back(item.first);
    return names;
}();

std::uint64_t counter(const Counters& c, const std::string& name) {
    for (const auto& item : counter_values(c))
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
        : cfg(load_config(config_path)), recs(load_trace(trace_path, cfg)), model(cfg) {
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
        for (std::size_t b = 0; b < f.step.read_bytes.size(); ++b)
            f.rdata |= static_cast<unsigned long long>(f.step.read_bytes[b]) << (8 * b);
        for (const auto& e : f.step.events) {
            if (e.kind == EventKind::MemWrite) f.writes.emplace_back(e.line, f.snap.memory.at(e.line));
            if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI)
                f.probes.emplace_back(e.agent, e.line, e.kind == EventKind::ProbeI ? 1u : 0u,
                                      cfg.mode == Mode::Region ? 1u : 0u);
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
        {"region_lines", c.region_lines}, {"cache_lines_per_agent", c.cache_lines_per_agent},
        {"directory_line_entries", c.directory_line_entries},
        {"directory_region_entries", c.directory_region_entries},
        {"read_grant", static_cast<std::uint64_t>(c.read_grant)}, {"seed", c.seed}};
    for (const auto& f : fields) {
        unsigned long long field = ~0ULL;
        check(dgc_config_field(f.first.c_str(), &field) == 0 && field == f.second, "config field " + f.first);
    }

    s.run_all();
    const auto path = env("DGC_DPI_TEST_DIR") + "/handoff-result.json";
    check(dgc_finish(7, 900, 42, path.c_str()) == 0, err());

    // The RTL result is the model result JSON with backend rtl plus an rtl object.
    std::ostringstream model_json;
    write_result_json(model_json, s.cfg, {s.metrics.counters(), s.recs.size(), s.model.snapshot()});
    auto expected = model_json.str();
    const std::string backend = "\"backend\": \"model\"";
    expected.replace(expected.find(backend), backend.size(), "\"backend\": \"rtl\"");
    expected.replace(expected.rfind("\n}"), 2,
                     ",\n  \"rtl\": {\n    \"fairness_bound_cycles\": 7,\n    \"watchdog_cycles\": 900,\n"
                     "    \"simulation_seed\": 42\n  }\n}");
    CHECK(read_file(path) == expected);
    CHECK(expected.find("\"memory_line_writes\": 2,") != std::string::npos);
    CHECK(expected.find("\"completed_records\": 7,") != std::string::npos);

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
        {"configs/region-default.yml", handoff_trace},
        {"configs/region-default.yml", "workloads/tests/region-read-sharing-v1.trace"},
        {"configs/region-default.yml", "workloads/tests/region-collateral-downgrade-v1.trace"},
        {"configs/region-default.yml", "workloads/tests/region-false-invalidation-v1.trace"},
        {"configs/region-default.yml", "workloads/tests/region-upgrade-promotion-v1.trace"},
        {"configs/region-default.yml", "workloads/tests/region-owner-miss-v1.trace"},
        {"configs/region-default.yml", "workloads/tests/region-boundary-v1.trace"},
        {"configs/region-evict.yml", "workloads/tests/region-release-v1.trace"},
        {"configs/region-evict.yml", "workloads/tests/region-table-evict-v1.trace"},
        {"configs/region-evict.yml", evict_trace}};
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
        Session s("configs/region-default.yml", trace);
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
                    "configs/region-default.yml", trace);
    expect_mismatch(3, [](Fake& f) { f.writes.at(2).second[63] ^= 1; },
                    "memory line 0x1080 data byte 63", "configs/region-default.yml", trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(3).valid = true; },
                    "directory slot 3 valid: rtl 1 model 0", "configs/region-default.yml", trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.pop_back(); },
                    "directory slot 3 not reported", "configs/region-default.yml", trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory_next_slot = 3; },
                    "directory pointer: rtl 3 model 1", "configs/region-default.yml", trace);
    {
        Session s("configs/region-default.yml", trace);
        expect_fail(dgc_dir_entry(4, 0, 0, 0, 0), "directory slot 4 out of range");
    }

    // E greater than L catches accidental bounds on L as well as arrays sized
    // from L. Every region entry must be reported, even if it is invalid.
    auto text = read_file("configs/region-default.yml");
    const auto key = std::string("directory_line_entries: 16");
    text.replace(text.find(key), key.size(), "directory_line_entries: 1");
    const auto more_regions = write_file("region-more-than-lines.yml", text);
    {
        Session s(more_regions, trace);
        s.run_all();
    }
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(3).valid = true; },
                    "directory slot 3 valid: rtl 1 model 0", more_regions, trace);

    // A one-entry region table forces an inclusive ProbeI with three dirty
    // returns. This is distinct from the demand's ProbeS exercised above.
    text = read_file("configs/region-default.yml");
    const auto region_key = std::string("directory_region_entries: 4");
    text.replace(text.find(region_key), region_key.size(), "directory_region_entries: 1");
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
        {"configs/dual-default.yml", handoff_trace},
        {"configs/dual-default.yml", "workloads/tests/dual-private-v1.trace"},
        {"configs/dual-one-slot.yml", "workloads/tests/dual-release-v1.trace"},
        {"configs/dual-small-e.yml", "workloads/tests/dual-region-evict-v1.trace"},
        {"configs/dual-default.yml", "workloads/tests/dual-line-precedence-v1.trace"},
        {"configs/dual-default.yml", "workloads/tests/dual-split-absent-v1.trace"},
        {"configs/dual-default.yml", "workloads/tests/dual-split-empties-v1.trace"},
        {"configs/dual-default.yml", "workloads/tests/dual-split-read-v1.trace"},
        {"configs/dual-small-l.yml", "workloads/tests/dual-split-victim-v1.trace"},
        {"configs/dual-default.yml", "workloads/tests/dual-split-write-v1.trace"},
        {"configs/dual-default.yml", "workloads/tests/region-collateral-downgrade-v1.trace"},
        {"configs/dual-default.yml", evict_trace}};
    for (const auto& item : cases) {
        Session s(item.first, item.second);
        s.run_all();
        const auto path = env("DGC_DPI_TEST_DIR") + "/dual-result.json";
        check(dgc_finish(1, 1, 0, path.c_str()) == 0, item.second + ": " + err());
        CHECK(read_file(path).find("\"mode\": \"dual\"") != std::string::npos);
    }

    const auto private_trace = "workloads/tests/dual-private-v1.trace";
    const std::string dual_config = "configs/dual-default.yml";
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
    expect_mismatch(0, [](Fake& f) { f.snap.dual_region_next_slot = 0; },
                    "region pointer: rtl 0 model 1", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.dual_regions.pop_back(); },
                    "region slot 3 not reported", dual_config, private_trace);
    // The line table is sized by L (16), not E (4), in dual mode.
    expect_mismatch(0, [](Fake& f) { f.snap.directory.at(15).valid = true; },
                    "directory slot 15 valid: rtl 1 model 0", dual_config, private_trace);
    expect_mismatch(0, [](Fake& f) { f.snap.directory.pop_back(); },
                    "directory slot 15 not reported", dual_config, private_trace);
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_entry(4, 0, 0, 0), "region slot 4 out of range");
    }
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_entry(0, 1, 0x1000, 2), "invalid valid 1 or owner 2");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0) == 0);
        expect_fail(dgc_region_entry(1, 0, 0, 0), "region slot 1 reported twice");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0) == 0);
        CHECK(dgc_region_presence(1, 0, 0) == 0);
        expect_fail(dgc_region_presence(1, 0, 0), "region slot 1 presence word 0 reported twice");
    }
    {
        Session s(dual_config, private_trace);
        expect_fail(dgc_region_presence(1, 0, 0), "presence reported before its entry");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0) == 0);
        expect_fail(dgc_region_presence(1, 1, 0), "presence word 1 out of range");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_entry(1, 0, 0, 0) == 0);
        expect_fail(dgc_region_presence(1, 0, 0x10), "set at or above line 4");
    }
    {
        Session s(dual_config, private_trace);
        CHECK(dgc_region_pointer(0) == 0);
        expect_fail(dgc_region_pointer(0), "region pointer reported twice");
    }
    // An unreported presence word names the slot and word.
    {
        Session s(dual_config, private_trace);
        auto f = s.next();
        f.snap.dual_regions.clear();
        CHECK(report(f, s.cfg) == 0);
        for (unsigned slot = 0; slot < 4; ++slot) {
            CHECK(dgc_region_entry(slot, 0, 0, 0) == 0);
            if (slot != 2) CHECK(dgc_region_presence(slot, 0, 0) == 0);
        }
        CHECK(dgc_region_pointer(1) == 0);
        expect_fail(dgc_complete(f.rec.seq, f.rdata), "seq 0 region slot 2 presence word 0 not reported");
    }
    // Outside dual mode there is no region table.
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_region_entry(0, 0, 0, 0), "region slot 0 out of range");
    }
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_region_pointer(0), "region pointer reported outside dual mode");
    }
    {
        Session s("configs/region-default.yml", handoff_trace);
        expect_fail(dgc_region_entry(0, 0, 0, 0), "region slot 0 out of range");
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
        CHECK(dgc_region_entry(0, 0, 0, 0) == 0);
        CHECK(dgc_region_presence(0, 1, 0xffffffff) == 0);
        expect_fail(dgc_region_presence(0, 2, 0), "presence word 2 out of range");
    }
}

// The fake RTL is a second model with the same config, so the adapter's
// comparison also covers GrantM for a GetS and the result's read_grant field.
void exclusive() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"configs/line-exclusive.yml", "workloads/tests/exclusive-private-v1.trace"},
        {"configs/line-exclusive.yml", "workloads/tests/exclusive-read-write-read-v1.trace"},
        {"configs/region-exclusive.yml", "workloads/tests/exclusive-region-collateral-v1.trace"},
        {"configs/dual-exclusive.yml", "workloads/tests/exclusive-dual-split-v1.trace"}};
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

void probe_scope() {
    expect_mismatch(3, [](Fake& f) { std::get<3>(f.probes.at(0)) = 1; },
                    "probe 0 scope: rtl region model line");
    expect_mismatch(2, [](Fake& f) { std::get<3>(f.probes.at(0)) = 0; },
                    "probe 0 scope: rtl line model region", "configs/region-default.yml",
                    "workloads/tests/region-collateral-downgrade-v1.trace");
    {
        Session s(handoff_config, handoff_trace);
        expect_fail(dgc_probe(0, 0x1000, 0, 2), "probe scope 2 is not 0 or 1");
    }
    {
        Session s("configs/region-default.yml", handoff_trace);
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
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].dirty = false; }, "cache 0 slot 0 dirty");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[1].slots[3].dirty = true; }, "cache 1 slot 3 dirty");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].line = 0x1040; }, "cache 0 slot 0 line");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].data[0] ^= 1; },
                    "cache 0 slot 0 data byte 0: rtl 0x89 model 0x88");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].slots[0].data[63] ^= 0x80; },
                    "cache 0 slot 0 data byte 63");
    expect_mismatch(0, [](Fake& f) { f.snap.caches[0].next_slot = 2; }, "cache 0 pointer: rtl 2 model 1");
    expect_mismatch(3, [](Fake& f) { f.snap.caches[1].next_slot = 0; }, "cache 1 pointer: rtl 0 model 1");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[0].valid = false; }, "directory slot 0 valid");
    expect_mismatch(0, [](Fake& f) { f.snap.directory[0].base = 0x2000; }, "directory slot 0 line");
    expect_mismatch(4, [](Fake& f) { f.snap.directory[0].state = DirectoryState::S; },
                    "directory slot 0 state: rtl S model M");
    expect_mismatch(3, [](Fake& f) { f.snap.directory[0].mask = 1; }, "directory slot 0 mask: rtl 0x1 model 0x3");
    expect_mismatch(0, [](Fake& f) { f.snap.directory_next_slot = 0; }, "directory pointer: rtl 0 model 1");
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
        {"cache 1 pointer not reported", [](Fake& f) { f.snap.caches[1].next_slot = 99; }},
        {"directory slot 15 not reported", [](Fake& f) { f.snap.directory[15].mask = 99; }},
        {"directory pointer not reported", [](Fake& f) { f.snap.directory_next_slot = 99; }},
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
            if (f.snap.caches[a].next_slot != 99)
                CHECK(dgc_cache_pointer(a, static_cast<unsigned>(f.snap.caches[a].next_slot)) == 0);
        }
        for (unsigned e = 0; e < 16; ++e) {
            const auto& entry = f.snap.directory[e];
            if (entry.mask != 99)
                CHECK(dgc_dir_entry(e, entry.valid, entry.base, static_cast<unsigned>(entry.state),
                                    entry.mask) == 0);
        }
        if (f.snap.directory_next_slot != 99)
            CHECK(dgc_dir_pointer(static_cast<unsigned>(f.snap.directory_next_slot)) == 0);
        for (const auto& name : counter_names)
            if (name != f.skip_counter) CHECK(dgc_counter(name.c_str(), counter(f.counters, name)) == 0);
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
        CHECK(dgc_cache_pointer(1, 0) == 0);
        expect_fail(dgc_cache_pointer(1, 0), "cache 1 pointer reported twice");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_dir_entry(3, 0, 0, 0, 0) == 0);
        expect_fail(dgc_dir_entry(3, 0, 0, 0, 0), "directory slot 3 reported twice");
    }
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_dir_pointer(0) == 0);
        expect_fail(dgc_dir_pointer(0), "directory pointer reported twice");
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
        expect_fail(dgc_open(path.c_str(), handoff_trace.c_str(), &n), "only line, region and dual modes");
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
    {
        Session s(handoff_config, handoff_trace);
        CHECK(dgc_counter("read_ops", 3) == 0);
        expect_fail(dgc_counter("read_ops", 3), "counter read_ops reported twice");
    }
    {
        Session s(handoff_config, handoff_trace);
        s.run_all();
        expect_fail(dgc_cache_pointer(0, 0), "all records are already complete");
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
        expect_fail(dgc_cache_pointer(2, 0), "agent 2 out of range");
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

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"handoff", handoff}, {"presets", presets}, {"region", region}, {"dual", dual}, {"exclusive", exclusive},
        {"probe-scope", probe_scope},
        {"mutations", mutations}, {"dont-care", dont_care}, {"shared-counters", shared_counter_mismatches},
        {"completeness", completeness}, {"errors", errors}};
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
