#include "dgc/replay.hpp"
#include "dgc/result.hpp"
#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace dgc;
unsigned checks = 0;
void check(bool condition, const std::string& text) {
    ++checks;
    if (!condition) throw std::runtime_error(text);
}
#define CHECK(condition) check((condition), #condition)

Config geometry(std::uint64_t cache = 2, std::uint64_t directory = 4) {
    return {Mode::Line, 65536, 64, 4, cache, directory, 4, ReadGrant::Shared, 0};
}
TraceRecord read(std::uint32_t seq, std::uint32_t agent, std::uint64_t address = 0x1000,
                 std::uint64_t size = 8, std::optional<std::uint64_t> value = std::nullopt) {
    return {seq, agent, Op::Read, address, size, value, std::nullopt};
}
TraceRecord write(std::uint32_t seq, std::uint32_t agent, std::uint64_t value,
                  std::uint64_t address = 0x1000, std::uint64_t size = 8) {
    return {seq, agent, Op::Write, address, size, value, std::nullopt};
}
template<class Error> void rejects(const std::function<void()>& action, const std::string& context) {
    try { action(); }
    catch (const Error& e) {
        check(std::string(e.what()).find(context) != std::string::npos,
              std::string("missing error context '") + context + "': " + e.what());
        return;
    }
    throw std::runtime_error("did not reject: " + context);
}
CacheLine& cached(ModelSnapshot& s, unsigned agent, std::uint64_t line = 0x1000) {
    for (auto& slot : s.caches.at(agent).slots)
        if (slot.state != CacheState::I && slot.line == line) return slot;
    throw std::runtime_error("missing cache line");
}
const CacheLine& cached(const ModelSnapshot& s, unsigned agent, std::uint64_t line = 0x1000) {
    return cached(const_cast<ModelSnapshot&>(s), agent, line);
}

struct Step {
    TraceRecord record;
    StepResult result;
    ModelSnapshot snapshot;
};

// Checks every record but the last, which is applied and returned unobserved so
// tests can corrupt copies of its result/snapshot. There are no model hooks.
struct Run {
    Config config;
    CoherenceModel model;
    ByteScoreboard board;
    explicit Run(const Config& c) : config(c), model(c), board(c) {}
    Step step(const TraceRecord& record) {
        auto result = model.apply(record);
        return {record, std::move(result), model.snapshot()};
    }
    Step until_last(const std::vector<TraceRecord>& records) {
        for (std::size_t i = 0; i + 1 < records.size(); ++i) {
            const auto s = step(records[i]);
            board.observe(s.record, s.result, s.snapshot);
        }
        return step(records.back());
    }
};
void corrupt(const ByteScoreboard& board, Step s, const std::function<void(Step&)>& change,
             const std::string& context, bool full_check = true) {
    auto copy = board;
    change(s);
    rejects<ModelError>([&] { copy.observe(s.record, s.result, s.snapshot, full_check); }, context);
}

void scoreboard_accepts_history() {
    Run run(geometry());
    for (const auto& r : {read(0, 0), write(1, 0, 0xaabb, 0x1002, 2),
                          read(2, 0, 0x1000, 8, 0x00000000aabb0000ULL),
                          read(3, 1, 0x1003, 1, 0xaa), write(4, 0, 0x5a, 0x103f, 1),
                          read(5, 1, 0x1038, 8, 0x5a00000000000000ULL),
                          {6, 1, Op::Handoff, 0x1000, 64, std::nullopt, 0},
                          write(7, 1, 0, 0x1002, 2), read(8, 1, 0x1000, 4, 0)}) {
        const auto s = run.step(r);
        run.board.observe(s.record, s.result, s.snapshot);
    }
    // Agent 1 now holds dirty zeroes over memory that still holds 0xaabb.
    const auto s = run.model.snapshot();
    CHECK(s.memory.at(0x1000)[2] == 0xbb && cached(s, 1).dirty && cached(s, 1).data[2] == 0);
    CHECK(s.next_seq == 9);
}

void scoreboard_dirty_and_memory() {
    // Dirty M data over stale backing memory is architecturally correct.
    Run run(geometry());
    const auto last = run.until_last({write(0, 0, 0x1122334455667788ULL), read(1, 1),
                                      write(2, 0, 0x8877665544332211ULL)});
    CHECK(last.snapshot.memory.at(0x1000)[0] == 0x88);
    CHECK(cached(last.snapshot, 0).data[0] == 0x11);
    auto good = run.board;
    good.observe(last.record, last.result, last.snapshot);
    corrupt(run.board, last, [](Step& s) { cached(s.snapshot, 0).data[0] ^= 1; }, "architectural memory");
    // Outside the store footprint: the trace never reads byte 0x1020.
    corrupt(run.board, last, [](Step& s) { cached(s.snapshot, 0).data[0x20] = 7; }, "architectural memory");
    // A clean copy that differs from memory is reported by the stable invariants.
    Run shared(geometry());
    const auto clean = shared.until_last({write(0, 0, 0x55), read(1, 1)});
    corrupt(shared.board, clean, [](Step& s) { cached(s.snapshot, 1).data[0] ^= 1; }, "invariant");
    // A dirty line holding only zero stores has no expected bytes and no memory
    // entry; only the cache scan brings it into the comparison.
    Run zeroes(geometry());
    const auto zero_store = zeroes.step(write(0, 0, 0));
    CHECK(zero_store.snapshot.memory.empty() && cached(zero_store.snapshot, 0).dirty);
    corrupt(zeroes.board, zero_store, [](Step& s) { cached(s.snapshot, 0).data[0x20] = 7; },
            "byte 0x1020 expected 0x0 actual 0x7");

    // Release the dirty line to memory: no cached copy remains.
    Run remote(geometry(1, 2));
    const auto evicted = remote.until_last({write(0, 0, 0x1122334455667788ULL), read(1, 0, 0x1040)});
    CHECK(evicted.snapshot.memory.count(0x1000) == 1);
    auto copy = remote.board;
    copy.observe(evicted.record, evicted.result, evicted.snapshot);
    corrupt(remote.board, evicted, [](Step& s) { s.snapshot.memory.at(0x1000)[3] ^= 1; }, "architectural memory");
    corrupt(remote.board, evicted, [](Step& s) { s.snapshot.memory.at(0x1000)[63] = 1; }, "architectural memory");
    corrupt(remote.board, evicted, [](Step& s) { s.snapshot.memory.erase(0x1000); }, "architectural memory");
    // An untouched line stored as zeroes still matches zero-default history.
    auto zero_line = evicted;
    zero_line.snapshot.memory[0x2000] = Bytes(64, 0);
    copy = remote.board;
    copy.observe(zero_line.record, zero_line.result, zero_line.snapshot);
    corrupt(remote.board, evicted, [](Step& s) { s.snapshot.memory[0x2000] = Bytes(64, 0); s.snapshot.memory[0x2000][5] = 9; },
            "architectural memory");
}

void scoreboard_reads() {
    Run run(geometry());
    const auto last = run.until_last({write(0, 0, 0x1122334455667788ULL), read(1, 1, 0x1002, 2)});
    CHECK((last.result.read_bytes == Bytes{0x66, 0x55}));
    corrupt(run.board, last, [](Step& s) { s.result.read_bytes[1] = 0; }, "read data");
    corrupt(run.board, last, [](Step& s) { s.result.read_bytes.pop_back(); }, "read length");
    corrupt(run.board, last, [](Step& s) { s.result.read_bytes.push_back(0); }, "read length");
    // The core does not check expectations, so a wrong literal reaches the scoreboard.
    Run expect(geometry());
    const auto wrong = expect.until_last({write(0, 0, 0x1122334455667788ULL),
                                          read(1, 1, 0x1002, 2, 0x5466)});
    corrupt(expect.board, wrong, [](Step&) {}, "read expectation");
    corrupt(expect.board, wrong, [](Step&) {}, "seq 1");
    corrupt(expect.board, wrong, [](Step&) {}, "0x1003");
    auto right = expect.board;
    auto fixed = wrong;
    fixed.record.value = 0x5566;
    right.observe(fixed.record, fixed.result, fixed.snapshot);
}

void scoreboard_metadata() {
    Run run(geometry());
    const auto last = run.until_last({write(0, 0, 3), read(1, 0)});
    corrupt(run.board, last, [](Step& s) { s.result.seq = 0; }, "completion");
    corrupt(run.board, last, [](Step& s) { s.result.agent = 1; }, "completion");
    corrupt(run.board, last, [](Step& s) { s.result.op = Op::Write; }, "completion");
    corrupt(run.board, last, [](Step& s) { s.snapshot.next_seq = 1; }, "completion");
    corrupt(run.board, last, [](Step& s) { s.snapshot.next_seq = 3; }, "completion");
    // Non-read operations must not return bytes.
    Run handoff(geometry());
    const auto h = handoff.until_last({write(0, 0, 3), {1, 0, Op::Handoff, 0x1000, 64, std::nullopt, 1}});
    corrupt(handoff.board, h, [](Step& s) { s.result.read_bytes = {0}; }, "read length");
    // A skipped record is a sequence error, even if the step itself is consistent.
    CoherenceModel model(geometry());
    ByteScoreboard board(geometry());
    model.apply(read(0, 0));
    const auto r = read(1, 0);
    const auto skipped = model.apply(r);
    rejects<ModelError>([&] { board.observe(r, skipped, model.snapshot()); }, "sequence");
}

void scoreboard_reset() {
    Run run(geometry());
    const auto s = run.step(write(0, 0, 0xff, 0x1000, 1));
    run.board.observe(s.record, s.result, s.snapshot);
    run.board.reset();
    run.model.reset();
    // Fresh history: seq 0 is expected again and the old store is forgotten.
    const auto cold = run.step(read(0, 1, 0x1000, 1, 0));
    run.board.observe(cold.record, cold.result, cold.snapshot);
    CHECK(cold.result.read_bytes == Bytes{0});
}


std::vector<std::uint64_t> fields(const Counters& c) {
    std::vector<std::uint64_t> result;
    for (const auto& item : counter_values(c)) result.push_back(item.second);
    return result;
}

void metrics_mapping() {
    // One event of every kind: only the documented increment sources count.
    StepResult step{0, 0, Op::Write, {}, {}};
    for (int kind = 0; kind <= static_cast<int>(EventKind::DirtyWriteback); ++kind)
        step.events.push_back({static_cast<EventKind>(kind), Cause::Coherence, 0, 0x1000,
                               std::nullopt, DataSource::None, 0x1000});
    step.events.push_back({EventKind::Invalidate, Cause::CacheReplacement, 0, 0, std::nullopt, DataSource::None});
    step.events.push_back({EventKind::DirtyWriteback, Cause::DirectoryReplacement, 0, 0, std::nullopt, DataSource::None});
    Metrics metrics;
    metrics.observe(step);
    // read/write/handoff, hits, misses, demand/release, memory r/w, downgrades,
    // invalidations by cause, dirty writebacks by cause.
    CHECK((fields(metrics.counters()) ==
           std::vector<std::uint64_t>{0, 1, 0, 1, 1, 1, 1, 2, 2, 1, 1, 1, 1, 1, 0, 0, 1, 0, 1, 0,
                                      0, 0, 0, 0, 0, 0, 0, 0}));
    metrics.reset();
    CHECK(fields(metrics.counters()) == std::vector<std::uint64_t>(counter_count, 0));
}

void replay_handoff() {
    std::ifstream config_file("configs/default.yml");
    std::ifstream trace_file("workloads/tests/producer-consumer-v1.trace");
    CHECK(config_file.is_open() && trace_file.is_open());
    const auto config = parse_config(config_file);
    const auto records = parse_trace(trace_file, config);
    const auto result = replay(config, records);
    CHECK(result.completed_records == 7);
    const auto& c = result.counters;
    CHECK(c.read_ops == 3 && c.write_ops == 2 && c.handoff_ops == 2);
    CHECK(c.directory_demand_lookups == 4 && c.directory_release_lookups == 0);
    CHECK(c.memory_line_reads == 4 && c.memory_line_writes == 2);
    CHECK(c.cache_read_hits == 1 && c.cache_write_hits == 0);
    CHECK(c.cache_data_misses == 3 && c.cache_permission_misses == 1);
    CHECK(c.invalidated_lines.coherence == 1 && c.downgraded_lines == 2);
    CHECK(c.dirty_writeback_lines.coherence == 2);
    CHECK(c.invalidated_lines.cache_replacement == 0 && c.invalidated_lines.directory_replacement == 0);
    CHECK(c.dirty_writeback_lines.cache_replacement == 0 && c.dirty_writeback_lines.directory_replacement == 0);
    // Seq 6 downgraded the accelerator: both copies are clean and memory is current.
    const auto& s = result.final_state;
    CHECK(s.next_seq == 7 && cached(s, 0).state == CacheState::S && !cached(s, 1).dirty);
    CHECK((Bytes(s.memory.at(0x1000).begin(), s.memory.at(0x1000).begin() + 8) ==
           Bytes{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88}));
}

void region_trace_replay() {
    // Hand-derived counts from workloads/tests/README.md, independent of the
    // implementation. Counter order is the shared diagnostics_v3 field order.
    struct Case {
        const char* trace;
        const char* config;
        Counters expected;
    };
    const std::vector<Case> cases{
        {"region-read-sharing", "region-default",
         {2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"region-collateral-downgrade", "region-default",
         {3, 1, 0, 0, 0, 4, 0, 4, 0, 4, 1, 2, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 2, 0, 0, 0, 1, 0, 0}},
        {"region-false-invalidation", "region-default",
         {3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 0, 0, {2, 0, 0, 0}, {0, 0, 0, 0}, 1, 0, 0, 0, 0, 1, 0, 0}},
        {"region-upgrade-promotion", "region-default",
         {2, 2, 0, 0, 1, 2, 1, 3, 0, 3, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"region-owner-miss", "region-default",
         {1, 2, 0, 0, 1, 2, 0, 2, 0, 2, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"region-release", "region-evict",
         {5, 2, 0, 0, 0, 7, 0, 7, 3, 7, 0, 0, {2, 3, 0, 0}, {0, 0, 0, 0}, 2, 0, 0, 0, 0, 2, 0, 0}},
        {"region-table-evict", "region-evict",
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 0, {0, 0, 3, 0}, {0, 0, 1, 0}, 0, 0, 0, 2, 0, 2, 0, 0}},
        {"region-boundary", "region-default",
         {2, 2, 0, 0, 0, 4, 0, 4, 0, 4, 2, 2, {0, 0, 0, 0}, {2, 0, 0, 0}, 0, 0, 0, 0, 0, 2, 0, 0}},
        {"producer-consumer", "region-default",
         {3, 2, 2, 1, 0, 3, 1, 4, 0, 4, 2, 2, {1, 0, 0, 0}, {2, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"line-evict", "region-evict",
         {11, 4, 0, 1, 1, 13, 0, 13, 7, 13, 4, 4, {2, 7, 0, 0}, {3, 1, 0, 0}, 2, 3, 0, 0, 0, 1, 0, 0}},
        {"line-boundary", "region-default",
         {9, 9, 2, 6, 6, 5, 1, 6, 0, 6, 3, 3, {1, 0, 0, 0}, {3, 0, 0, 0}, 0, 0, 0, 0, 0, 2, 0, 0}},
        {"region-last-dirty-release", "region-one-slot",
         {3, 2, 0, 0, 0, 4, 1, 5, 1, 5, 2, 1, {1, 1, 0, 0}, {1, 1, 0, 0}, 1, 0, 0, 0, 0, 1, 0, 0}},
        {"region-write-miss-promotion", "region-default",
         {3, 2, 0, 0, 1, 4, 0, 4, 0, 4, 2, 2, {1, 0, 0, 0}, {2, 0, 0, 0}, 1, 1, 0, 0, 0, 1, 0, 0}},
        {"region-reverse-dirty", "region-default",
         {4, 4, 0, 0, 0, 7, 1, 8, 0, 8, 4, 4, {3, 0, 0, 0}, {4, 0, 0, 0}, 3, 4, 0, 0, 0, 1, 0, 0}},
        {"region-requester-victim", "region-one-entry",
         {3, 2, 0, 0, 0, 5, 0, 5, 0, 5, 2, 0, {0, 0, 3, 0}, {0, 0, 2, 0}, 0, 0, 0, 2, 0, 1, 0, 0}},
        {"line-boundary", "region-r1-one-slot",
         {9, 9, 2, 5, 6, 6, 1, 7, 2, 7, 3, 3, {1, 2, 2, 0}, {3, 0, 0, 0}, 0, 0, 0, 2, 0, 1, 0, 0}},
        {"line-evict", "region-r1-evict",
         {11, 4, 0, 1, 0, 13, 1, 14, 3, 14, 4, 2, {1, 3, 6, 0}, {2, 1, 1, 0}, 0, 0, 0, 5, 0, 2, 0, 0}},
    };
    for (const auto& test : cases) {
        std::ifstream config_file(std::string("configs/") + test.config + ".yml");
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records); // Includes the byte scoreboard per record.
        CHECK(result.completed_records == records.size());
        const auto actual = counter_values(result.counters);
        const auto expected = counter_values(test.expected);
        CHECK(actual.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            check(actual[i] == expected[i], std::string(test.trace) + " on " + test.config + " " +
                  expected[i].first +
                  ": expected " + std::to_string(expected[i].second) +
                  ", got " + std::to_string(actual[i].second));
    }
}

void dual_trace_replay() {
    // Hand-derived counts from workloads/tests/README.md (Dual mode), made before
    // running the model. Counter order is the shared diagnostics_v3 field order.
    struct Case {
        const char* trace;
        const char* config;
        Counters expected;
    };
    const std::vector<Case> cases{
        {"dual-private", "dual-default",
         {3, 2, 0, 1, 2, 2, 0, 2, 0, 2, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"dual-split-read", "dual-default",
         {1, 3, 0, 0, 1, 3, 0, 3, 0, 3, 1, 1, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"dual-split-write", "dual-default",
         {1, 3, 0, 1, 0, 3, 0, 3, 0, 3, 1, 0, {1, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"dual-split-absent", "dual-default",
         {2, 2, 0, 1, 0, 2, 1, 3, 0, 3, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 0}},
        {"dual-line-precedence", "dual-default",
         {1, 3, 0, 0, 0, 4, 0, 4, 0, 4, 2, 1, {1, 0, 0, 0}, {2, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"dual-release", "dual-one-slot",
         {2, 1, 0, 0, 0, 3, 0, 3, 1, 3, 1, 0, {0, 1, 0, 0}, {0, 1, 0, 0}, 0, 0, 0, 0, 0, 2, 0, 0}},
        {"dual-split-empties", "dual-default",
         {2, 2, 0, 0, 1, 3, 0, 3, 0, 3, 1, 1, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"dual-region-evict", "dual-small-e",
         {4, 3, 0, 1, 0, 6, 0, 6, 0, 6, 3, 1, {0, 0, 3, 0}, {1, 0, 2, 0}, 0, 0, 0, 2, 1, 1, 1, 1}},
        {"dual-split-victim", "dual-small-l",
         {2, 3, 0, 0, 0, 5, 0, 5, 0, 5, 3, 1, {1, 0, 0, 1}, {2, 0, 0, 1}, 0, 0, 1, 0, 1, 1, 2, 2}},
        {"producer-consumer", "dual-default",
         {3, 2, 2, 1, 0, 3, 1, 4, 0, 4, 2, 2, {1, 0, 0, 0}, {2, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"line-evict", "dual-default",
         {11, 4, 0, 5, 0, 9, 1, 10, 0, 10, 4, 4, {1, 0, 0, 0}, {4, 0, 0, 0}, 0, 0, 0, 0, 4, 1, 4, 3}},
        {"line-boundary", "dual-default",
         {9, 9, 2, 6, 6, 5, 1, 6, 0, 6, 3, 3, {1, 0, 0, 0}, {3, 0, 0, 0}, 0, 0, 0, 0, 2, 1, 2, 2}},
    };
    for (const auto& test : cases) {
        std::ifstream config_file(std::string("configs/") + test.config + ".yml");
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records); // Includes the byte scoreboard per record.
        CHECK(result.completed_records == records.size());
        const auto actual = counter_values(result.counters);
        const auto expected = counter_values(test.expected);
        CHECK(actual.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            check(actual[i] == expected[i], std::string(test.trace) + " on " + test.config + " " +
                  expected[i].first +
                  ": expected " + std::to_string(expected[i].second) +
                  ", got " + std::to_string(actual[i].second));
    }
}

// Hand-derived counts from workloads/tests/README.md (Exclusive read grant), made
// before running the model. Counter order is the shared diagnostics_v3 field order.
void exclusive_trace_replay() {
    struct Case {
        const char* trace;
        const char* config;
        Counters expected;
    };
    const std::vector<Case> cases{
        {"exclusive-private", "line-exclusive",
         {1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0}},
        {"exclusive-private", "region-exclusive",
         {1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"exclusive-private", "dual-exclusive",
         {1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"exclusive-read-read", "line-exclusive",
         {2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0}},
        {"exclusive-read-read", "region-exclusive",
         {2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"exclusive-read-read", "dual-exclusive",
         {2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"exclusive-read-write", "line-exclusive",
         {1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, {1, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0}},
        {"exclusive-read-write", "region-exclusive",
         {1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, {1, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"exclusive-read-write", "dual-exclusive",
         {1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, {1, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"exclusive-read-write-read", "line-exclusive",
         {2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0}},
        {"exclusive-read-write-read", "region-exclusive",
         {2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}},
        {"exclusive-read-write-read", "dual-exclusive",
         {2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}},
        {"exclusive-region-collateral", "region-exclusive",
         {4, 0, 0, 1, 0, 3, 0, 3, 0, 3, 0, 2, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 2, 0, 0, 0, 1, 0, 0}},
        {"exclusive-dual-split", "dual-exclusive",
         {2, 2, 0, 1, 1, 2, 0, 2, 0, 2, 0, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 0}},
    };
    for (const auto& test : cases) {
        std::ifstream config_file(std::string("configs/") + test.config + ".yml");
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        CHECK(config.read_grant == ReadGrant::Exclusive);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records);
        CHECK(result.completed_records == records.size());
        const auto actual = counter_values(result.counters);
        const auto expected = counter_values(test.expected);
        CHECK(actual.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            check(actual[i] == expected[i], std::string(test.trace) + " on " + test.config + " " +
                  expected[i].first + ": expected " + std::to_string(expected[i].second) +
                  ", got " + std::to_string(actual[i].second));
    }
    // Every other hand-written trace must still replay with the byte scoreboard
    // passing, each in its own mode with the exclusive grant.
    const std::vector<std::pair<const char*, const char*>> others{
        {"producer-consumer", "line-exclusive"}, {"line-evict", "line-exclusive"},
        {"line-boundary", "line-exclusive"},
        {"region-read-sharing", "region-exclusive"}, {"region-collateral-downgrade", "region-exclusive"},
        {"region-false-invalidation", "region-exclusive"}, {"region-upgrade-promotion", "region-exclusive"},
        {"region-owner-miss", "region-exclusive"}, {"region-release", "region-exclusive"},
        {"region-table-evict", "region-exclusive"}, {"region-boundary", "region-exclusive"},
        {"region-last-dirty-release", "region-exclusive"}, {"region-write-miss-promotion", "region-exclusive"},
        {"region-reverse-dirty", "region-exclusive"}, {"region-requester-victim", "region-exclusive"},
        {"dual-private", "dual-exclusive"}, {"dual-split-read", "dual-exclusive"},
        {"dual-split-write", "dual-exclusive"}, {"dual-split-absent", "dual-exclusive"},
        {"dual-line-precedence", "dual-exclusive"}, {"dual-release", "dual-exclusive"},
        {"dual-split-empties", "dual-exclusive"}, {"dual-region-evict", "dual-exclusive"},
        {"dual-split-victim", "dual-exclusive"}, {"producer-consumer", "dual-exclusive"},
        {"line-evict", "dual-exclusive"}, {"line-boundary", "dual-exclusive"},
    };
    for (const auto& [trace, config_name] : others) {
        std::ifstream config_file(std::string("configs/") + config_name + ".yml");
        std::ifstream trace_file(std::string("workloads/tests/") + trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records);
        check(result.completed_records == records.size(),
              std::string(trace) + " on " + config_name + ": incomplete");
    }
}

// Region-mode traces have no hand counts in dual mode. They must replay with the
// byte scoreboard passing, and dual mode sends no REGION-scope probes.
void region_traces_in_dual_mode() {
    const std::vector<std::pair<const char*, const char*>> traces{
        {"region-read-sharing", "region-default"},
        {"region-collateral-downgrade", "region-default"},
        {"region-false-invalidation", "region-default"},
        {"region-upgrade-promotion", "region-default"},
        {"region-owner-miss", "region-default"},
        {"region-release", "region-evict"},
        {"region-table-evict", "region-evict"},
        {"region-boundary", "region-default"},
        {"region-last-dirty-release", "region-one-slot"},
        {"region-write-miss-promotion", "region-default"},
        {"region-reverse-dirty", "region-default"},
        {"region-requester-victim", "region-one-entry"},
    };
    // Each trace on dual-default, then on its own region geometry in dual mode.
    for (const auto& [trace, region_config] : traces)
        for (const char* config_name : {"dual-default", region_config}) {
            std::ifstream config_file(std::string("configs/") + config_name + ".yml");
            std::ifstream trace_file(std::string("workloads/tests/") + trace + "-v1.trace");
            CHECK(config_file.is_open() && trace_file.is_open());
            auto config = parse_config(config_file);
            config.mode = Mode::Dual;
            const auto records = parse_trace(trace_file, config);
            const auto result = replay(config, records);
            const std::string context = std::string(trace) + " on " + config_name + " in dual mode";
            check(result.completed_records == records.size(), context + ": incomplete");
            check(result.counters.false_invalidated_lines == 0, context + ": false invalidation");
            check(result.counters.collateral_downgraded_lines == 0, context + ": collateral downgrade");
        }
}

void replay_replacements() {
    // Capacity-1 cache: a dirty PutM is one writeback, one memory write, one release.
    auto c = replay(geometry(1, 4), {write(0, 0, 0x1122334455667788ULL), read(1, 0, 0x1040),
                                     read(2, 0, 0x1000, 8, 0x1122334455667788ULL)}).counters;
    CHECK(c.directory_release_lookups == 2 && c.directory_demand_lookups == 3);
    CHECK(c.dirty_writeback_lines.cache_replacement == 1 && c.memory_line_writes == 1);
    CHECK(c.invalidated_lines.cache_replacement == 2 && c.invalidated_lines.coherence == 0);
    CHECK(c.dirty_writeback_lines.coherence == 0 && c.dirty_writeback_lines.directory_replacement == 0);
    // Capacity-1 directory: the victim's holders are invalidated, dirty data written once.
    c = replay(geometry(2, 1), {write(0, 0, 0x1122334455667788ULL), read(1, 0),
                                read(2, 1, 0x1040), read(3, 0, 0x1000, 8, 0x1122334455667788ULL)}).counters;
    CHECK(c.invalidated_lines.directory_replacement == 2 && c.invalidated_lines.cache_replacement == 0);
    CHECK(c.dirty_writeback_lines.directory_replacement == 1 && c.memory_line_writes == 1);
    CHECK(c.directory_release_lookups == 0 && c.cache_read_hits == 1);
    // A downgrade with writeback is not an invalidation.
    c = replay(geometry(), {write(0, 0, 9), read(1, 1, 0x1000, 8, 9)}).counters;
    CHECK(c.downgraded_lines == 1 && c.dirty_writeback_lines.coherence == 1);
    CHECK(c.invalidated_lines.coherence == 0 && c.memory_line_writes == 1);
}

void replay_boundaries() {
    const auto empty = replay(geometry(), {});
    CHECK(empty.completed_records == 0 && empty.final_state.next_seq == 0);
    CHECK(fields(empty.counters) == std::vector<std::uint64_t>(counter_count, 0));
    CHECK(empty.final_state.memory.empty());
    // EOF does not drain: the store stays dirty and memory is never written.
    const std::vector<TraceRecord> store{write(0, 0, 0xabcd, 0x1000, 2)};
    const auto stored = replay(geometry(), store);
    CHECK(stored.counters.memory_line_writes == 0 && stored.counters.memory_line_reads == 1);
    CHECK(stored.final_state.memory.empty() && cached(stored.final_state, 0).dirty);
    // Each call starts cold: the second run's zero read is unaffected by the first.
    CHECK(fields(replay(geometry(), store).counters) == fields(stored.counters));
    CHECK(replay(geometry(), {read(0, 1, 0x1000, 2, 0)}).counters.cache_data_misses == 1);
}

void replay_rejections() {
    // Rejected before execution: a malformed late record, a sequence gap, a mode.
    rejects<InputError>([] { replay(geometry(), {read(0, 0), read(1, 0), read(2, 0, 0x1001, 8)}); },
                        "seq 2");
    rejects<InputError>([] { replay(geometry(), {read(0, 0), read(2, 0)}); }, "seq");
    // Validation precedes execution: seq 1 would fail the scoreboard, but the
    // malformed seq 2 is reported first as an input error.
    rejects<InputError>([] { replay(geometry(), {write(0, 0, 1), read(1, 1, 0x1000, 1, 2),
                                                 read(2, 0, 0x1001, 8)}); }, "seq 2");
    auto unsupported = geometry();
    unsupported.mode = Mode::Software;
    rejects<InputError>([&] { replay(unsupported, {}); }, "line");
    auto invalid = geometry();
    invalid.line_bytes = 48;
    rejects<InputError>([&] { replay(invalid, {}); }, "line_bytes");
    // A wrong expected value aborts the run with seq and address.
    rejects<ModelError>([] { replay(geometry(), {write(0, 0, 1), read(1, 1, 0x1000, 1, 2)}); },
                        "seq 1 read expectation: byte 0x1000 expected 0x2 actual 0x1");
}

void region_result_json() {
    auto config = geometry();
    config.mode = Mode::Region;
    std::ostringstream out;
    write_result_json(out, config, replay(config, {read(0, 0)}));
    CHECK(out.str().find("\"mode\": \"region\"") != std::string::npos);
    CHECK(out.str().find("\"measurement_scope\": \"diagnostics_v3\"") != std::string::npos);
}

// Table-specific counters follow the event's table, and the split counters and
// split_replacement appear only in dual mode.
void dual_metrics() {
    Config config{Mode::Dual, 65536, 64, 4, 4, 1, 2, ReadGrant::Shared, 0};
    // Agent 0's lines and agent 1's second region are private; agent 1's write to
    // 0x1000 splits it (line entry, owner transfer); agent 0's read of 0x1140
    // splits the other region, evicting that line entry as a split replacement.
    const auto result = replay(config, {write(0, 0, 0x11), write(1, 0, 0x12, 0x1040),
                                        write(2, 1, 0x22, 0x1100), write(3, 1, 0x23),
                                        read(4, 0, 0x1140)});
    const auto& c = result.counters;
    CHECK(c.peak_region_entries_live == 2 && c.peak_line_entries_live == 1);
    CHECK(c.line_directory_evictions == 1 && c.region_directory_evictions == 0);
    CHECK(c.split_line_allocations == 2 && c.split_owner_transfers == 1);
    CHECK(c.invalidated_lines.split_replacement == 1 && c.dirty_writeback_lines.split_replacement == 1);
    CHECK(c.invalidated_lines.directory_replacement == 0 && c.dirty_writeback_lines.directory_replacement == 0);
    CHECK(c.invalidated_lines.coherence == 1 && c.dirty_writeback_lines.coherence == 1);
    CHECK(c.false_invalidated_lines == 0);
    std::ostringstream out;
    write_result_json(out, config, result);
    CHECK(out.str().find("\"mode\": \"dual\"") != std::string::npos);
    CHECK(out.str().find("\"split_replacement\": 1") != std::string::npos);
    CHECK(out.str().find("\"split_owner_transfers\": 1\n") != std::string::npos);
    // A line-mode run reports only the line table and no split activity.
    const auto line = replay(geometry(), {write(0, 0, 1), read(1, 1)}).counters;
    CHECK(line.peak_line_entries_live == 1 && line.peak_region_entries_live == 0);
    CHECK(line.region_directory_evictions == 0 && line.split_line_allocations == 0);
}

void shared_metrics() {
    const auto json = [](const Config& config, const Counters& counters) {
        std::ostringstream out;
        ReplayResult result;
        result.counters = counters;
        write_result_json(out, config, result);
        return out.str();
    };
    auto config = geometry(2, 1);
    // Two holders evicted together still cost one directory entry.
    auto c = replay(config, {read(0, 0), read(1, 1), read(2, 1, 0x1040)}).counters;
    CHECK(json(config, c).find("\"line_directory_evictions\": 1") != std::string::npos);
    CHECK(json(config, c).find("\"peak_line_entries_live\": 1") != std::string::npos);
    // A release frees the old entry; allocating another is not an eviction.
    c = replay(geometry(1, 2), {write(0, 0, 1), read(1, 0, 0x1040)}).counters;
    CHECK(json(config, c).find("\"line_directory_evictions\": 0") != std::string::npos);
    CHECK(json(config, c).find("\"peak_line_entries_live\": 1") != std::string::npos);
    Metrics metrics;
    CoherenceModel model(config);
    metrics.observe(model.apply(read(0, 0)));
    metrics.reset();
    CHECK(json(config, metrics.counters()).find("\"peak_line_entries_live\": 0") != std::string::npos);
    model.reset();
    metrics.observe(model.apply(read(0, 0)));
    CHECK(json(config, metrics.counters()).find("\"peak_line_entries_live\": 1") != std::string::npos);

    config.mode = Mode::Region;
    // Only one of the two downgraded lines is the target, even with a byte offset.
    c = replay(config, {write(0, 0, 1), write(1, 0, 2, 0x1040),
                        read(2, 1, 0x1002, 2), write(3, 1, 3, 0x1080)}).counters;
    CHECK(c.downgraded_lines == 2 && c.invalidated_lines.coherence == 2);
    CHECK(json(config, c).find("\"collateral_downgraded_lines\": 1") != std::string::npos);
    CHECK(json(config, c).find("\"false_invalidated_lines\": 2") != std::string::npos);
    // Directory replacement with non-target lines is excluded from both subsets.
    config.directory_region_entries = 1;
    c = replay(config, {write(0, 0, 1), write(1, 0, 2, 0x1040), read(2, 1, 0x1100)}).counters;
    CHECK(c.invalidated_lines.directory_replacement == 2);
    CHECK(json(config, c).find("\"false_invalidated_lines\": 0") != std::string::npos);
    CHECK(json(config, c).find("\"collateral_downgraded_lines\": 0") != std::string::npos);
}

void result_json() {
    std::ifstream config_file("configs/default.yml");
    std::ifstream trace_file("workloads/tests/producer-consumer-v1.trace");
    const auto config = parse_config(config_file);
    std::ostringstream out;
    write_result_json(out, config, replay(config, parse_trace(trace_file, config)));
    CHECK(out.str() ==
        "{\n"
        "  \"schema_version\": 1,\n"
        "  \"status\": \"success\",\n"
        "  \"backend\": \"model\",\n"
        "  \"mode\": \"line\",\n"
        "  \"measurement_scope\": \"diagnostics_v3\",\n"
        "  \"completed_records\": 7,\n"
        "  \"configuration\": {\n"
        "    \"mode\": \"line\",\n"
        "    \"memory_bytes\": 65536,\n"
        "    \"line_bytes\": 64,\n"
        "    \"region_lines\": 4,\n"
        "    \"cache_lines_per_agent\": 8,\n"
        "    \"directory_line_entries\": 16,\n"
        "    \"directory_region_entries\": 4,\n"
        "    \"read_grant\": \"shared\",\n"
        "    \"seed\": 0\n"
        "  },\n"
        "  \"counters\": {\n"
        "    \"read_ops\": 3,\n"
        "    \"write_ops\": 2,\n"
        "    \"handoff_ops\": 2,\n"
        "    \"cache_read_hits\": 1,\n"
        "    \"cache_write_hits\": 0,\n"
        "    \"cache_data_misses\": 3,\n"
        "    \"cache_permission_misses\": 1,\n"
        "    \"directory_demand_lookups\": 4,\n"
        "    \"directory_release_lookups\": 0,\n"
        "    \"memory_line_reads\": 4,\n"
        "    \"memory_line_writes\": 2,\n"
        "    \"downgraded_lines\": 2,\n"
        "    \"invalidated_lines\": {\n"
        "      \"coherence\": 1,\n"
        "      \"cache_replacement\": 0,\n"
        "      \"directory_replacement\": 0,\n"
        "      \"split_replacement\": 0\n"
        "    },\n"
        "    \"dirty_writeback_lines\": {\n"
        "      \"coherence\": 2,\n"
        "      \"cache_replacement\": 0,\n"
        "      \"directory_replacement\": 0,\n"
        "      \"split_replacement\": 0\n"
        "    },\n"
        "    \"false_invalidated_lines\": 0,\n"
        "    \"collateral_downgraded_lines\": 0,\n"
        "    \"line_directory_evictions\": 0,\n"
        "    \"region_directory_evictions\": 0,\n"
        "    \"peak_line_entries_live\": 1,\n"
        "    \"peak_region_entries_live\": 0,\n"
        "    \"split_line_allocations\": 0,\n"
        "    \"split_owner_transfers\": 0\n"
        "  }\n"
        "}\n");
    // Full 64-bit counters and the seed are written as exact decimal integers.
    ReplayResult big;
    big.counters.read_ops = 18446744073709551615ULL;
    auto seeded = geometry();
    seeded.seed = 4294967295U;
    std::ostringstream wide;
    write_result_json(wide, seeded, big);
    CHECK(wide.str().find("\"read_ops\": 18446744073709551615,") != std::string::npos);
    CHECK(wide.str().find("\"seed\": 4294967295\n") != std::string::npos);
}

// ---- Directed regression ----------------------------------------------------

bool same(const std::optional<TransactionKey>& a, const std::optional<TransactionKey>& b) {
    return a.has_value() == b.has_value() &&
           (!a || (a->requester == b->requester && a->id == b->id));
}

// Logical order for one completed record, from docs/protocol.md: a local
// outcome; for a data miss, an optional complete release; one demand;
// inclusive-victim probes, then coherence probes, each answered by its holder
// (dirty data written back to memory) before the next; then the memory read,
// grant, Commit and CommitAck. Probe targets must be exactly the set the
// transition table requires, given the state before the record.
// This is stricter than the docs where the atomic model is: holders are probed
// one at a time and a writeback completes before the holder's ProbeDone. It is
// not a checker for RTL ordering, which may legally overlap these.
void check_order(const TraceRecord& rec, const StepResult& r, std::uint64_t line_bytes,
                 const ModelSnapshot& before) {
    const auto& e = r.events;
    if (rec.op == Op::Handoff) { CHECK(e.empty()); return; }
    std::size_t i = 0;
    const auto at = [&](EventKind kind) { return i < e.size() && e[i].kind == kind; };
    const auto next = [&](EventKind kind, std::uint32_t agent, std::uint64_t line,
                          const std::optional<TransactionKey>& key, Cause cause) {
        check(i < e.size(), "seq " + std::to_string(rec.seq) + ": events end early");
        const auto& ev = e[i];
        check(ev.kind == kind && ev.agent == agent && ev.line == line && ev.cause == cause &&
              same(ev.transaction, key),
              "seq " + std::to_string(rec.seq) + ": event " + std::to_string(i) + " out of protocol order");
        ++i;
    };
    const auto requester = rec.agent;
    const auto line = rec.address - rec.address % line_bytes;
    check(!e.empty(), "missing local outcome");
    const auto outcome = e[0].kind;
    next(outcome, requester, line, std::nullopt, Cause::Coherence);
    if (outcome == EventKind::ReadHit || outcome == EventKind::WriteHit) {
        CHECK(outcome == (rec.op == Op::Read ? EventKind::ReadHit : EventKind::WriteHit));
        CHECK(e.size() == 1);
        return;
    }
    CHECK(outcome == EventKind::DataMiss || (outcome == EventKind::PermissionMiss && rec.op == Op::Write));
    const auto writeback = [&](std::uint32_t holder, std::uint64_t dirty, const TransactionKey& key, Cause cause) {
        next(EventKind::DirtyWriteback, holder, dirty, key, cause);
        next(EventKind::MemWrite, key.requester, dirty, key, cause);
        next(EventKind::MemAck, key.requester, dirty, key, cause);
    };
    std::optional<std::uint64_t> released;
    if (at(EventKind::PutS) || at(EventKind::PutM)) {
        // A cache releases its victim completely before requesting new data.
        CHECK(outcome == EventKind::DataMiss && e[i].transaction && e[i].line != line);
        const auto kind = e[i].kind;
        const auto victim = e[i].line;
        released = victim;
        const auto key = *e[i].transaction;
        next(kind, requester, victim, key, Cause::CacheReplacement);
        if (kind == EventKind::PutM) writeback(requester, victim, key, Cause::CacheReplacement);
        if (at(EventKind::DirectoryFree)) {
            const auto found = std::find_if(before.directory.begin(), before.directory.end(),
                [&](const DirectoryEntry& entry) { return entry.valid && entry.base == victim; });
            CHECK(found != before.directory.end() && found->mask == (1U << requester));
            next(EventKind::DirectoryFree, requester, victim, key, Cause::CacheReplacement);
        }
        next(EventKind::ReleaseAck, requester, victim, key, Cause::CacheReplacement);
        next(EventKind::Invalidate, requester, victim, key, Cause::CacheReplacement);
    }
    const auto get = rec.op == Op::Write ? EventKind::GetM : EventKind::GetS;
    check(at(get) && e[i].transaction, "seq " + std::to_string(rec.seq) + ": missing demand");
    const auto key = *e[i].transaction;
    next(get, requester, line, key, Cause::Coherence);
    const auto probes = [&](Cause cause, std::uint64_t target) {
        std::uint32_t probed = 0;
        long last = -1;
        while ((at(EventKind::ProbeS) || at(EventKind::ProbeI)) && e[i].cause == cause) {
            const auto holder = e[i].agent;
            const bool invalidate = e[i].kind == EventKind::ProbeI;
            CHECK(static_cast<long>(holder) > last); // Agent-ID order, one probe each.
            last = holder;
            probed |= 1U << holder;
            // Only an inclusive victim probe can reach the requester itself.
            CHECK(cause == Cause::DirectoryReplacement ? invalidate : holder != requester);
            if (cause == Cause::Coherence) CHECK(invalidate == (rec.op == Op::Write));
            next(e[i].kind, holder, target, key, cause);
            if (at(EventKind::ProbeData)) {
                next(EventKind::ProbeData, holder, target, key, cause);
                writeback(holder, target, key, cause);
            }
            if (at(invalidate ? EventKind::Invalidate : EventKind::Downgrade))
                next(invalidate ? EventKind::Invalidate : EventKind::Downgrade, holder, target, key, cause);
            next(EventKind::ProbeDone, holder, target, key, cause);
        }
        return probed;
    };
    const auto prior = [&](std::uint64_t target) -> const DirectoryEntry* {
        for (const auto& slot : before.directory) if (slot.valid && slot.base == target) return &slot;
        return nullptr;
    };
    const auto self = 1U << requester;
    if (at(EventKind::ProbeI) && e[i].cause == Cause::DirectoryReplacement) {
        CHECK(outcome == EventKind::DataMiss && e[i].line != line);
        // Every holder of the victim, less the requester if it just released it.
        const auto victim = e[i].line;
        const auto* old = prior(victim);
        check(old != nullptr, "seq " + std::to_string(rec.seq) + ": victim was not tracked");
        const auto holders = old->mask & ~(released == victim ? self : 0U);
        check(probes(Cause::DirectoryReplacement, victim) == holders,
              "seq " + std::to_string(rec.seq) + ": wrong victim probe targets");
        next(EventKind::DirectoryEvict, requester, victim, key, Cause::DirectoryReplacement);
    }
    if (at(EventKind::DirectoryAllocate)) {
        CHECK(prior(line) == nullptr);
        next(EventKind::DirectoryAllocate, requester, line, key, Cause::Coherence);
    }
    // Transition table: GetM probes every other holder; GetS probes only a
    // different M owner; U/absent and S-for-GetS probe nobody.
    const auto* old = prior(line);
    const std::uint32_t holders = !old ? 0U
        : rec.op == Op::Write ? old->mask & ~self
        : old->state == DirectoryState::M ? old->mask & ~self : 0U;
    check(probes(Cause::Coherence, line) == holders,
          "seq " + std::to_string(rec.seq) + ": wrong coherence probe targets");
    // Memory is read only after every probe and writeback has completed.
    next(EventKind::MemRead, requester, line, key, Cause::Coherence);
    next(EventKind::MemData, requester, line, key, Cause::Coherence);
    // GrantM for a GetS (owner refetch) needs a registered owner without a copy,
    // which line-mode releases and inclusive replacement never leave behind.
    next(rec.op == Op::Write ? EventKind::GrantM : EventKind::GrantS, requester, line, key, Cause::Coherence);
    next(EventKind::Commit, requester, line, key, Cause::Coherence);
    next(EventKind::CommitAck, requester, line, key, Cause::Coherence);
    CHECK(i == e.size());
}

struct Checked {
    std::vector<StepResult> steps;
    std::vector<ModelSnapshot> states; // After each record.
    Counters counters;
};

// The replay() loop, keeping each step for inspection, plus logical ordering and
// requester-ID checks: IDs are consecutive per requester and only GetS/GetM/
// PutS/PutM consume them (never hits, HANDOFF, or probe responses).
Checked checked(const Config& config, std::vector<TraceRecord> records) {
    for (std::size_t i = 0; i < records.size(); ++i) records[i].seq = static_cast<std::uint32_t>(i);
    CoherenceModel model(config);
    ByteScoreboard board(config);
    Metrics metrics;
    Checked run;
    std::array<std::uint32_t, agent_count> ids{};
    for (const auto& record : records) {
        const auto before = run.states.empty() ? model.snapshot() : run.states.back();
        auto result = model.apply(record);
        auto state = model.snapshot();
        board.observe(record, result, state);
        metrics.observe(result);
        check_order(record, result, config.line_bytes, before);
        for (const auto& e : result.events)
            if (e.kind == EventKind::GetS || e.kind == EventKind::GetM ||
                e.kind == EventKind::PutS || e.kind == EventKind::PutM)
                check(e.transaction->id == ids.at(e.transaction->requester)++,
                      "seq " + std::to_string(record.seq) + ": requester IDs not consecutive");
        check(state.next_transaction_id == ids, "seq " + std::to_string(record.seq) + ": ID counter drift");
        run.steps.push_back(std::move(result));
        run.states.push_back(std::move(state));
    }
    run.counters = metrics.counters();
    check(fields(replay(config, records).counters) == fields(run.counters), "replay() disagrees");
    return run;
}

std::size_t count(const StepResult& r, EventKind kind) {
    std::size_t n = 0;
    for (const auto& e : r.events) n += e.kind == kind;
    return n;
}
const Event& first(const StepResult& r, EventKind kind) {
    for (const auto& e : r.events) if (e.kind == kind) return e;
    throw std::runtime_error("missing event");
}
const DirectoryEntry* entry(const ModelSnapshot& s, std::uint64_t line) {
    for (const auto& slot : s.directory) if (slot.valid && slot.base == line) return &slot;
    return nullptr;
}
TraceRecord handoff(std::uint32_t agent, std::uint64_t address, std::uint64_t size) {
    return {0, agent, Op::Handoff, address, size, std::nullopt, 1 - agent};
}
constexpr std::uint64_t L(unsigned i) { return 0x1000 + 0x40 * i; }

void directed_widths() {
    // Every width at line starts, interiors and line ends, overlapping partial
    // stores, zero stores over data, and the first/last bytes of memory. The
    // scoreboard checks every byte; the literals are an independent hand check.
    checked(geometry(8, 16), {
        write(0, 0, 0x11, 0x2000, 1), write(0, 0, 0x2222, 0x2002, 2),
        write(0, 0, 0x44444444, 0x2004, 4), write(0, 0, 0x8888888888888888ULL, 0x2008, 8),
        read(0, 1, 0x2000, 8, 0x4444444422220011ULL), read(0, 1, 0x2008, 8, 0x8888888888888888ULL),
        read(0, 1, 0x2001, 1, 0), read(0, 1, 0x2006, 2, 0x4444),
        write(0, 0, 0x0102030405060708ULL, 0x2038, 8), write(0, 0, 0xff, 0x203f, 1),
        write(0, 0, 0, 0x203c, 2),
        read(0, 1, 0x2038, 8, 0xff02000005060708ULL), read(0, 1, 0x203c, 4, 0xff020000),
        read(0, 1, 0x203e, 2, 0xff02), read(0, 1, 0x2000, 4, 0x22220011),
        write(0, 0, 0xdeadbeefcafef00dULL, 0, 8), write(0, 0, 0x0123456789abcdefULL, 0xfff8, 8),
        write(0, 0, 0x5a, 0xffff, 1),
        read(0, 1, 0xfff8, 8, 0x5a23456789abcdefULL), read(0, 1, 0, 8, 0xdeadbeefcafef00dULL),
        read(0, 1, 0xffff, 1, 0x5a), handoff(1, 0, 65536), read(0, 0, 0x1000, 8, 0)});
    // The largest configurable memory: the last line ends exactly at 2^31.
    auto big = geometry(8, 16);
    big.memory_bytes = std::uint64_t{1} << 31;
    const auto run = checked(big, {
        write(0, 0, 0x1122334455667788ULL, 0x7ffffff8, 8), write(0, 0, 0, 0x7fffffff, 1),
        read(0, 1, 0x7ffffff8, 8, 0x0022334455667788ULL), read(0, 1, 0x7fffffff, 1, 0),
        write(0, 1, 0xffffffff, 0, 4), read(0, 0, 0, 8, 0xffffffff),
        handoff(0, 0, std::uint64_t{1} << 31)});
    CHECK(run.states.back().memory.size() == 2); // Sparse: only written lines.
}

void directed_transitions() {
    const auto run = checked(geometry(), {
        read(0, 0), read(0, 0), read(0, 1),               // miss, private S hit, shared read
        write(0, 0, 0x1111111111111111ULL),                // S-to-M upgrade invalidates agent 1
        write(0, 0, 0x22222222, 0x1004, 4),                // M write hit
        read(0, 1, 0x1000, 8, 0x2222222211111111ULL),      // dirty owner read transfer
        write(0, 1, 0x3333, 0x1000, 2),                    // upgrade invalidates clean agent 0
        write(0, 0, 0),                                    // dirty owner write transfer
        write(0, 0, 0, 0x1000, 1),                         // zero store hit
        read(0, 1, 0x1000, 8, 0),
        write(0, 1, 0xaaaaaaaaaaaaaaaaULL, L(1)),          // other lines of the same region
        write(0, 0, 0xbbbbbbbbbbbbbbbbULL, L(2)),
        read(0, 1, L(1), 8, 0xaaaaaaaaaaaaaaaaULL), read(0, 0, L(2), 8, 0xbbbbbbbbbbbbbbbbULL)});
    CHECK((fields(run.counters) ==
           std::vector<std::uint64_t>{7, 7, 0, 3, 2, 7, 2, 9, 0, 9, 3, 2, 3, 0, 0, 0, 3, 0, 0, 0,
                                      0, 0, 0, 0, 3, 0, 0, 0}));
    CHECK(count(run.steps[3], EventKind::ProbeI) == 1 && count(run.steps[3], EventKind::ProbeData) == 0);
    CHECK(first(run.steps[5], EventKind::ProbeS).agent == 0 && count(run.steps[5], EventKind::Downgrade) == 1);
    CHECK(count(run.steps[7], EventKind::ProbeData) == 1 && count(run.steps[7], EventKind::Invalidate) == 1);
    // Line mode tracks lines independently: same-region writers never probe.
    for (const auto step : {10, 11})
        CHECK(count(run.steps[step], EventKind::ProbeS) + count(run.steps[step], EventKind::ProbeI) == 0);
    const auto& s = run.states.back();
    CHECK(entry(s, L(0))->state == DirectoryState::S && entry(s, L(0))->mask == 3);
    CHECK(entry(s, L(1))->state == DirectoryState::M && entry(s, L(1))->mask == 2);
    CHECK(entry(s, L(2))->state == DirectoryState::M && entry(s, L(2))->mask == 1);
}

void directed_evictions() {
    const auto run = checked(geometry(1, 4), {
        write(0, 0, 0x0123456789abcdefULL), read(0, 1, L(0), 8, 0x0123456789abcdefULL),
        read(0, 0, L(1), 8, 0),            // clean PutS; agent 1 still shares L0
        read(0, 1, L(2)),                  // last sharer leaves: L0's entry is freed
        write(0, 0, 0x5555555555555555ULL, L(1)), // upgrade in place, no release
        read(0, 0, L(0), 8, 0x0123456789abcdefULL), // dirty PutM of L1
        read(0, 1, L(1), 8, 0x5555555555555555ULL)});
    CHECK((fields(run.counters) ==
           std::vector<std::uint64_t>{5, 2, 0, 0, 0, 6, 1, 7, 4, 7, 2, 1, 0, 4, 0, 0, 1, 1, 0, 0,
                                      0, 0, 0, 0, 2, 0, 0, 0}));
    CHECK(entry(run.states[2], L(0))->mask == 2 && entry(run.states[2], L(0))->state == DirectoryState::S);
    CHECK(entry(run.states[3], L(0)) == nullptr);
    CHECK(count(run.steps[2], EventKind::PutS) == 1 && count(run.steps[2], EventKind::MemWrite) == 0);
    CHECK(count(run.steps[4], EventKind::PutS) + count(run.steps[4], EventKind::PutM) == 0);
    CHECK(first(run.steps[5], EventKind::PutM).line == L(1));
    CHECK(first(run.steps[5], EventKind::MemWrite).cause == Cause::CacheReplacement);
}

void directed_directory() {
    const auto run = checked(geometry(2, 1), {
        read(0, 0), read(0, 1),                       // L0 shared by both agents
        write(0, 1, 0x7777777777777777ULL, L(1)),     // victim L0: both holders, requester included
        write(0, 0, 0x9999999999999999ULL, L(2)),     // victim L1: dirty data written back
        read(0, 1, L(1), 8, 0x7777777777777777ULL),   // dirty data survived replacement
        read(0, 0, L(2), 8, 0x9999999999999999ULL)});
    CHECK((fields(run.counters) ==
           std::vector<std::uint64_t>{4, 2, 0, 0, 0, 6, 0, 6, 0, 6, 2, 0, 0, 0, 5, 0, 0, 0, 2, 0,
                                      0, 0, 4, 0, 1, 0, 0, 0}));
    // Victim probes name the victim line and carry the triggering demand's key.
    std::vector<std::uint32_t> holders;
    for (const auto& e : run.steps[2].events)
        if (e.kind == EventKind::ProbeI) {
            CHECK(e.line == L(0) && e.cause == Cause::DirectoryReplacement);
            CHECK(e.transaction->requester == 1 && e.transaction->id == 1);
            holders.push_back(e.agent);
        }
    CHECK((holders == std::vector<std::uint32_t>{0, 1}));
    CHECK(first(run.steps[3], EventKind::DirtyWriteback).line == L(1));
    CHECK(first(run.steps[3], EventKind::DirtyWriteback).agent == 1);

    // The requester's own dirty line as the victim: it must write its data back
    // before the demand proceeds, or the reread of L0 returns stale zeros.
    const auto own = checked(geometry(2, 1), {
        write(0, 0, 0x1234, L(0)), read(0, 0, L(1)), read(0, 0, L(0), 8, 0x1234)});
    CHECK(first(own.steps[1], EventKind::ProbeData).agent == 0);
    CHECK(first(own.steps[1], EventKind::ProbeData).cause == Cause::DirectoryReplacement);

    // A cache release and a directory victim in one record. Agent 0 releases L0
    // (agent 1 still shares it), then the full directory evicts L0, so only
    // agent 1 is probed.
    const auto both = checked(geometry(2, 2), {
        read(0, 0, L(0)), read(0, 0, L(1)), read(0, 1, L(0)), read(0, 0, L(2))});
    CHECK(first(both.steps[3], EventKind::PutS).line == L(0));
    CHECK(count(both.steps[3], EventKind::ProbeI) == 1);
    CHECK(first(both.steps[3], EventKind::ProbeI).agent == 1 && first(both.steps[3], EventKind::ProbeI).line == L(0));
    CHECK(entry(both.states[3], L(0)) == nullptr && entry(both.states[3], L(2)) != nullptr);
}

void directed_pointers() {
    // Cache: wrap, victim at the pointer, no movement on hits/upgrades/probes,
    // and the first cyclic invalid slot wins over a valid slot at the pointer.
    auto run = checked(geometry(3, 8), {
        read(0, 0, L(0)), read(0, 0, L(1)), read(0, 0, L(2)), read(0, 0, L(3)),
        read(0, 0, L(1)), write(0, 0, 1, L(1)), write(0, 1, 2, L(2)),
        read(0, 0, L(4)), read(0, 0, L(5)), read(0, 0, L(6))});
    const auto slot = [&](std::size_t step, std::size_t index) { return run.states[step].caches[0].slots[index]; };
    CHECK(run.states[2].caches[0].next_slot == 0);
    CHECK(first(run.steps[3], EventKind::PutS).line == L(0) && slot(3, 0).line == L(3));
    for (const auto step : {3, 4, 5, 6}) CHECK(run.states[step].caches[0].next_slot == 1);
    for (const auto step : {4, 5, 6}) CHECK(run.states[step].directory_next_slot == run.states[3].directory_next_slot);
    CHECK(slot(6, 2).state == CacheState::I);
    CHECK(count(run.steps[7], EventKind::PutS) == 0 && slot(7, 2).line == L(4));
    CHECK(run.states[7].caches[0].next_slot == 0);
    CHECK(first(run.steps[8], EventKind::PutS).line == L(3) && run.states[8].caches[0].next_slot == 1);
    CHECK(first(run.steps[9], EventKind::PutM).line == L(1) && run.states[9].caches[0].next_slot == 2);

    // Two cache holes, at slots 0 and 2, with the pointer at 1 (valid). The scan
    // starts at the pointer, so slot 2 wins; a scan from slot 0 would not.
    run = checked(geometry(3, 8), {
        read(0, 0, L(0)), read(0, 0, L(1)), read(0, 0, L(2)), read(0, 0, L(3)),
        write(0, 1, 3, L(3)), write(0, 1, 2, L(2)), read(0, 0, L(4))});
    CHECK(slot(5, 0).state == CacheState::I && slot(5, 1).state != CacheState::I);
    CHECK(slot(5, 2).state == CacheState::I && run.states[5].caches[0].next_slot == 1);
    CHECK(count(run.steps[6], EventKind::PutS) == 0 && slot(6, 2).line == L(4));
    CHECK(slot(6, 0).state == CacheState::I);

    // Directory: wrap and victim at the pointer; all holders invalidated.
    run = checked(geometry(4, 2), {
        read(0, 0, L(0)), read(0, 0, L(1)), read(0, 0, L(2)), read(0, 0, L(1)),
        read(0, 1, L(1)), read(0, 0, L(3)), read(0, 0, L(1), 8, 0)});
    CHECK(run.states[1].directory_next_slot == 0);
    CHECK(first(run.steps[2], EventKind::ProbeI).line == L(0) && run.states[2].directory[0].base == L(2));
    for (const auto step : {2, 3, 4}) CHECK(run.states[step].directory_next_slot == 1);
    CHECK(count(run.steps[5], EventKind::ProbeI) == 2 && run.states[5].directory[1].base == L(3));
    CHECK(run.states[5].directory_next_slot == 0 && run.states[6].directory[0].base == L(1));

    // Directory holes from releases: the scan takes the first invalid slot.
    run = checked(geometry(1, 3), {
        read(0, 0, L(0)), read(0, 1, L(1)), read(0, 1, L(2)), read(0, 1, L(3)), read(0, 1, L(4))});
    const auto& d = run.states[3].directory;
    CHECK(d[0].base == L(0) && d[1].valid && d[1].base == L(3) && !d[2].valid);
    CHECK(run.states[3].directory_next_slot == 2);
    CHECK(run.states[4].directory[2].base == L(4) && !run.states[4].directory[1].valid);
    CHECK(run.states[4].directory_next_slot == 0);
}

void directed_eof() {
    // Dirty data in both caches at EOF is never drained to memory.
    const auto run = checked(geometry(), {write(0, 0, 1, L(0)), write(0, 1, 2, L(1)),
                                          {0, 0, Op::Handoff, L(0), 64, std::nullopt, 1}});
    CHECK(run.states.back().memory.empty() && run.counters.memory_line_writes == 0);
    CHECK(cached(run.states.back(), 0, L(0)).dirty && cached(run.states.back(), 1, L(1)).dirty);
    // Replaying the test trace through the ordering checker as well.
    std::ifstream config_file("configs/default.yml");
    std::ifstream trace_file("workloads/tests/producer-consumer-v1.trace");
    const auto config = parse_config(config_file);
    CHECK(checked(config, parse_trace(trace_file, config)).counters.memory_line_reads == 4);
}

// Without a full check the scoreboard still checks completion, read data, and
// the lines the record touched; anything else waits for the next full check.
void scoreboard_touched_lines_only() {
    // The last record is a read hit on 0x1000; line 0x2000 is cached but untouched.
    Run run(geometry());
    const auto last = run.until_last({write(0, 0, 0x11), write(1, 0, 0x22, 0x2000), read(2, 0, 0x1000, 8, 0x11)});
    auto accepted = run.board;
    accepted.observe(last.record, last.result, last.snapshot, false);

    corrupt(run.board, last, [](Step& s) { s.result.read_bytes[0] ^= 1; }, "read data", false);
    corrupt(run.board, last, [](Step& s) { s.result.seq = 9; }, "completion", false);
    corrupt(run.board, last, [](Step& s) { cached(s.snapshot, 0).data[1] = 5; }, "architectural memory", false);

    auto corrupt_untouched = [](Step& s) { cached(s.snapshot, 0, 0x2000).data[0] ^= 1; };
    auto skipping = run.board;
    auto unchecked = last;
    corrupt_untouched(unchecked);
    skipping.observe(unchecked.record, unchecked.result, unchecked.snapshot, false);
    corrupt(run.board, last, corrupt_untouched, "architectural memory");

    // The same holds for an invariant violation outside the record's lines.
    Run shared(geometry());
    const auto clean = shared.until_last({write(0, 0, 0x55), read(1, 1), write(2, 0, 0x66, 0x2000)});
    auto clean_changed = clean;
    cached(clean_changed.snapshot, 1).data[0] ^= 1;
    auto still_accepted = shared.board;
    still_accepted.observe(clean_changed.record, clean_changed.result, clean_changed.snapshot, false);
    corrupt(shared.board, clean, [](Step& s) { cached(s.snapshot, 1).data[0] ^= 1; }, "invariant");

    // A line named only by an event (an eviction victim) is still compared.
    Run remote(geometry(1, 2));
    const auto evicted = remote.until_last({write(0, 0, 0x1122334455667788ULL), read(1, 0, 0x1040)});
    corrupt(remote.board, evicted, [](Step& s) { s.snapshot.memory.at(0x1000)[3] ^= 1; },
            "architectural memory", false);
}

// replay() with a sparser full check gives the same result, and the last record
// is always fully checked.
void replay_full_check_interval() {
    const std::vector<TraceRecord> records{write(0, 0, 0x1122334455667788ULL), read(1, 0, 0x1040),
                                           read(2, 1, 0x1000, 8, 0x1122334455667788ULL),
                                           write(3, 1, 0x99, 0x1040), read(4, 0, 0x1040, 8, 0x99)};
    const auto every = replay(geometry(1, 4), records);
    for (const std::uint64_t interval : {2, 3, 5, 1000}) {
        const auto sparse = replay(geometry(1, 4), records, interval);
        CHECK(fields(sparse.counters) == fields(every.counters));
        CHECK(sparse.completed_records == every.completed_records);
        CHECK(sparse.final_state.memory == every.final_state.memory);
        CHECK(sparse.final_state.next_seq == every.final_state.next_seq);
    }
    rejects<InputError>([&] { replay(geometry(), records, 0); }, "full_check_every");
    // A wrong literal is a per-record check at any interval.
    rejects<ModelError>([] { replay(geometry(), {write(0, 0, 1), read(1, 1, 0x1000, 1, 2)}, 1000); },
                        "read expectation");
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"scoreboard-history", scoreboard_accepts_history},
        {"scoreboard-memory", scoreboard_dirty_and_memory},
        {"scoreboard-reads", scoreboard_reads},
        {"scoreboard-metadata", scoreboard_metadata},
        {"scoreboard-reset", scoreboard_reset},
        {"scoreboard-touched-lines", scoreboard_touched_lines_only},
        {"full-check-interval", replay_full_check_interval},
        {"metrics", metrics_mapping}, {"handoff", replay_handoff},
        {"replacements", replay_replacements}, {"boundaries", replay_boundaries},
        {"rejections", replay_rejections}, {"json", result_json}, {"region-json", region_result_json}, {"dual-metrics", dual_metrics}, {"shared-metrics", shared_metrics},
        {"region-traces", region_trace_replay},
        {"dual-traces", [] { dual_trace_replay(); region_traces_in_dual_mode(); }},
        {"exclusive-traces", exclusive_trace_replay},
        {"widths", directed_widths}, {"transitions", directed_transitions},
        {"evictions", directed_evictions}, {"directory", directed_directory},
        {"pointers", directed_pointers}, {"eof", directed_eof}};
    unsigned ran = 0;
    for (const auto& test : tests) {
        if (argc == 2 && test.first != argv[1]) continue;
        try { test.second(); }
        catch (const std::exception& e) { std::cerr << test.first << ": FAIL: " << e.what() << '\n'; return 1; }
        ++ran;
        std::cout << test.first << ": PASS\n";
    }
    if (argc > 2 || ran == 0) { std::cerr << "invalid test selection\n"; return 1; }
    std::cout << "replay tests: PASS (" << ran << " groups, " << checks << " checks)\n";
}
