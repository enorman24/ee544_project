#include "dgc/replay.hpp"
#include "dgc/result.hpp"
#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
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

// configs/default.yml, or configs/<mode>/<name>.yml for a name such as line-evict.
std::string config_path(const std::string& name) {
    if (name == "default") return "configs/default.yml";
    return "configs/" + name.substr(0, name.find('-')) + "/" + name + ".yml";
}

// Two agents, fully associative tables, and the default protocol options.
Config geometry(std::uint64_t cache = 2, std::uint64_t directory = 4) {
    Config c;
    c.mode = Mode::Line;
    c.memory_bytes = 65536;
    c.line_bytes = 64;
    c.region_lines = 4;
    c.agent_count = 2;
    c.cpu_agents = 1;
    c.cpu_cache_lines = c.accel_cache_lines = c.cache_ways = cache;
    c.directory_line_entries = c.directory_line_ways = directory;
    c.directory_region_entries = c.directory_region_ways = 4;
    return c;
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
    Metrics metrics(geometry());
    metrics.observe(step);
    // read/write/handoff, hits, misses, demand/release, memory r/w, downgrades,
    // invalidations by cause, dirty writebacks by cause.
    CHECK((fields(metrics.counters()) ==
           std::vector<std::uint64_t>{0, 1, 0, 1, 1, 1, 1, 2, 2, 1, 1, 1, 1, 1, 0, 0, 1, 0, 1, 0,
                                      0, 0, 0, 0, 0, 0, 0, 0}));
    // Each of the 17 message kinds is one coherence message with a 10-byte
    // header; PutM, GrantS, ProbeData, MemWrite and MemData carry a 64-byte
    // line. This GrantM names no data source, so it is a grant without data.
    const auto& v = metrics.v4_counters();
    const auto traffic = [&](Opcode op) { return v.traffic_by_opcode[static_cast<std::size_t>(op)][0]; };
    const auto link = [&](Link l) { return v.traffic_by_link[static_cast<std::size_t>(l)]; };
    std::uint64_t coherence = 0, other = 0;
    for (const auto& row : v.traffic_by_opcode) {
        coherence += row[0].messages;
        for (std::size_t cause = 1; cause < traffic_cause_count; ++cause) other += row[cause].messages;
    }
    CHECK(coherence == 17 && other == 0);
    CHECK(traffic(Opcode::GetS).messages == 1 && traffic(Opcode::GetS).control_bytes == 10);
    CHECK(traffic(Opcode::GetS).payload_bytes == 0 && traffic(Opcode::GetS).logical_bytes == 10);
    CHECK(traffic(Opcode::MemData).payload_bytes == 64 && traffic(Opcode::MemData).logical_bytes == 74);
    CHECK(traffic(Opcode::GrantM).payload_bytes == 0 && v.permission_only_grants == 1);
    CHECK(traffic(Opcode::Upgrade).messages == 0 && traffic(Opcode::FwdData).messages == 0);
    // Cache to directory: GetS, GetM, PutS, PutM, ProbeData, ProbeDone, Commit.
    CHECK(link(Link::CacheToDirectory).messages == 7 && link(Link::CacheToDirectory).payload_bytes == 128);
    // Directory to cache: GrantS, GrantM, ReleaseAck, ProbeS, ProbeI, CommitAck.
    CHECK(link(Link::DirectoryToCache).messages == 6 && link(Link::DirectoryToCache).payload_bytes == 64);
    CHECK(link(Link::DirectoryToMemory).messages == 2 && link(Link::DirectoryToMemory).payload_bytes == 64);
    CHECK(link(Link::MemoryToDirectory).messages == 2 && link(Link::MemoryToDirectory).logical_bytes == 84);
    CHECK(link(Link::CacheToCache).messages == 0 && v.empty_probe_targets == 0);
    // An empty probe is counted at its ProbeDone; a grant with data has a payload.
    StepResult more{1, 0, Op::Read, {}, {}};
    more.events.push_back({EventKind::ProbeDone, Cause::DirectoryReplacement, 1, 0x1000, std::nullopt,
                           DataSource::None, 0x1000});
    more.events.back().empty_probe = true;
    more.events.push_back({EventKind::GrantM, Cause::Coherence, 0, 0x1000, std::nullopt, DataSource::Memory, 0x1000});
    // The protocol options' events: Upgrade is a demand, FwdData a cache-to-cache
    // line, and a silent eviction counts but sends nothing.
    more.events.push_back({EventKind::Upgrade, Cause::Coherence, 0, 0x1000, std::nullopt, DataSource::None, 0x1000});
    more.events.push_back({EventKind::FwdData, Cause::Coherence, 1, 0x1000, std::nullopt, DataSource::Cache, 0x1000});
    more.events.push_back({EventKind::SilentEviction, Cause::CacheReplacement, 0, 0x1040, std::nullopt,
                           DataSource::None, 0x1040});
    metrics.observe(more);
    CHECK(metrics.counters().directory_demand_lookups == 3);
    CHECK(traffic(Opcode::Upgrade).messages == 1 && traffic(Opcode::Upgrade).payload_bytes == 0);
    CHECK(traffic(Opcode::FwdData).messages == 1 && traffic(Opcode::FwdData).payload_bytes == 64);
    CHECK(link(Link::CacheToCache).messages == 1 && link(Link::CacheToCache).logical_bytes == 74);
    CHECK(v.forwarded_lines == 1 && v.silent_evictions == 1);
    CHECK(v.traffic_by_opcode[static_cast<std::size_t>(Opcode::PutS)][1].messages == 0);
    CHECK(v.empty_probe_targets == 1 && v.permission_only_grants == 1);
    CHECK(v.traffic_by_opcode[static_cast<std::size_t>(Opcode::ProbeDone)][2].messages == 1);
    CHECK(traffic(Opcode::GrantM).messages == 2 && traffic(Opcode::GrantM).payload_bytes == 64);
    metrics.reset();
    CHECK(fields(metrics.counters()) == std::vector<std::uint64_t>(counter_count, 0));
    for (const auto& item : v4_counter_values(metrics.v4_counters())) CHECK(item.second == 0);
    // Two software causes and 4 scalars, then 19 opcodes x 5 causes and 5 links, 4 counts each.
    CHECK(v4_counter_values(metrics.v4_counters()).size() == 2 + 4 + (19 * 5 + 5) * 4);
    // At 16 agents the header is 5 + 32 + 2 * 5 + 32 + 1 = 80 bits, still 10 bytes.
    auto wide = geometry();
    wide.agent_count = 16;
    Metrics sixteen(wide);
    sixteen.observe(step);
    CHECK(sixteen.v4_counters().traffic_by_opcode[0][0].control_bytes == 10);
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

std::uint64_t messages(const V4Counters& v, Opcode opcode) {
    std::uint64_t n = 0;
    for (const auto& by_cause : v.traffic_by_opcode[static_cast<std::size_t>(opcode)]) n += by_cause.messages;
    return n;
}

// Identities between the traffic and the diagnostics_v3 counters. Each demand
// gets exactly one grant or FwdData. The scalars are 0 unless their option is
// on; under notify every probe target holds a line in the probe's scope, except
// with the owner bypass.
void check_traffic_totals(const Config& config, const ReplayResult& result, const std::string& context) {
    const auto& c = result.counters;
    const auto& v = result.v4_counters;
    const auto demands = c.directory_demand_lookups, releases = c.directory_release_lookups;
    check(messages(v, Opcode::GetS) + messages(v, Opcode::GetM) + messages(v, Opcode::Upgrade) == demands &&
          messages(v, Opcode::Commit) == demands && messages(v, Opcode::CommitAck) == demands,
          context + ": demand messages");
    check(messages(v, Opcode::GrantS) + messages(v, Opcode::GrantM) + messages(v, Opcode::FwdData) == demands,
          context + ": one grant per demand");
    check(messages(v, Opcode::PutS) + messages(v, Opcode::PutM) == releases &&
          messages(v, Opcode::ReleaseAck) == releases, context + ": release messages");
    check(messages(v, Opcode::MemRead) == c.memory_line_reads && messages(v, Opcode::MemData) == c.memory_line_reads,
          context + ": memory reads");
    check(messages(v, Opcode::MemWrite) == c.memory_line_writes && messages(v, Opcode::MemAck) == c.memory_line_writes,
          context + ": memory writes");
    check(messages(v, Opcode::PutM) == c.dirty_writeback_lines.cache_replacement &&
          messages(v, Opcode::ProbeData) == c.dirty_writeback_lines.coherence +
              c.dirty_writeback_lines.directory_replacement + c.dirty_writeback_lines.split_replacement,
          context + ": dirty lines");
    check(messages(v, Opcode::ProbeDone) == messages(v, Opcode::ProbeS) + messages(v, Opcode::ProbeI),
          context + ": one ProbeDone per probe");
    TrafficCounts by_opcode, by_link;
    const auto add = [](TrafficCounts& sum, const TrafficCounts& t) {
        sum.messages += t.messages;
        sum.control_bytes += t.control_bytes;
        sum.payload_bytes += t.payload_bytes;
        sum.logical_bytes += t.logical_bytes;
    };
    for (const auto& row : v.traffic_by_opcode)
        for (const auto& t : row) {
            check(t.logical_bytes == t.control_bytes + t.payload_bytes, context + ": logical bytes");
            add(by_opcode, t);
        }
    for (const auto& t : v.traffic_by_link) add(by_link, t);
    check(by_opcode.messages == by_link.messages && by_opcode.logical_bytes == by_link.logical_bytes &&
          by_opcode.payload_bytes == by_link.payload_bytes, context + ": link totals");
    check(v.forwarded_lines == messages(v, Opcode::FwdData) &&
          v.forwarded_lines == v.traffic_by_link[static_cast<std::size_t>(Link::CacheToCache)].messages &&
          v.permission_only_grants == messages(v, Opcode::Upgrade), context + ": option messages");
    check((config.dirty_transfer == DirtyTransfer::Forward || v.forwarded_lines == 0) &&
          (config.upgrade_grant == UpgradeGrant::Permission || v.permission_only_grants == 0) &&
          (config.clean_eviction == CleanEviction::Silent ||
           (v.silent_evictions == 0 && (owner_bypass(config) || v.empty_probe_targets == 0))),
          context + ": v4 scalars");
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
        std::ifstream config_file(config_path(test.config));
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records); // Includes the byte scoreboard per record.
        CHECK(result.completed_records == records.size());
        check_traffic_totals(config, result, std::string(test.trace) + " on " + test.config);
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
        std::ifstream config_file(config_path(test.config));
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records); // Includes the byte scoreboard per record.
        CHECK(result.completed_records == records.size());
        check_traffic_totals(config, result, std::string(test.trace) + " on " + test.config);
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
        std::ifstream config_file(config_path(test.config));
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        CHECK(config.read_grant == ReadGrant::Exclusive);
        const auto records = parse_trace(trace_file, config);
        const auto result = replay(config, records);
        CHECK(result.completed_records == records.size());
        check_traffic_totals(config, result, std::string(test.trace) + " on " + test.config);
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
        std::ifstream config_file(config_path(config_name));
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
            std::ifstream config_file(config_path(config_name));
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
    CHECK(out.str().find("\"measurement_scope\": \"diagnostics_v4\"") != std::string::npos);
}

// Table-specific counters follow the event's table, and the split counters and
// split_replacement appear only in dual mode.
void dual_metrics() {
    Config config;
    config.mode = Mode::Dual;
    config.memory_bytes = 65536;
    config.line_bytes = 64;
    config.region_lines = 4;
    config.agent_count = 2;
    config.cpu_agents = 1;
    config.cpu_cache_lines = config.accel_cache_lines = config.cache_ways = 4;
    config.directory_line_entries = config.directory_line_ways = 1;
    config.directory_region_entries = config.directory_region_ways = 2;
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
    CHECK(out.str().find("\"split_owner_transfers\": 1,\n") != std::string::npos);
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
    Metrics metrics(config);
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
    config.directory_region_entries = config.directory_region_ways = 1;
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
    const auto replayed = replay(config, parse_trace(trace_file, config));
    write_result_json(out, config, replayed);
    // The diagnostics_v3 counters and the first traffic entry; the rest of the
    // traffic is checked by traffic-traces, and the link totals end the result.
    const std::string start =
        "{\n"
        "  \"schema_version\": 1,\n"
        "  \"status\": \"success\",\n"
        "  \"backend\": \"model\",\n"
        "  \"mode\": \"line\",\n"
        "  \"measurement_scope\": \"diagnostics_v4\",\n"
        "  \"completed_records\": 7,\n"
        "  \"configuration\": {\n"
        "    \"mode\": \"line\",\n"
        "    \"memory_bytes\": 65536,\n"
        "    \"line_bytes\": 64,\n"
        "    \"region_lines\": 4,\n"
        "    \"agent_count\": 2,\n"
        "    \"cpu_agents\": 1,\n"
        "    \"cpu_cache_lines\": 8,\n"
        "    \"accel_cache_lines\": 8,\n"
        "    \"cache_ways\": 8,\n"
        "    \"directory_line_entries\": 16,\n"
        "    \"directory_line_ways\": 16,\n"
        "    \"directory_region_entries\": 4,\n"
        "    \"directory_region_ways\": 4,\n"
        "    \"replacement\": \"round_robin\",\n"
        "    \"read_grant\": \"shared\",\n"
        "    \"dirty_transfer\": \"memory\",\n"
        "    \"upgrade_grant\": \"data\",\n"
        "    \"clean_eviction\": \"notify\",\n"
        "    \"owner_bypass_entries\": 0,\n"
        "    \"owner_bypass_ways\": 1,\n"
        "    \"region_entry\": \"coarse\",\n"
        "    \"dual_merge\": \"none\",\n"
        "    \"dual_pool_entries\": 0,\n"
        "    \"dual_pool_ways\": 1,\n"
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
        "      \"split_replacement\": 0,\n"
        "      \"software\": 0\n"
        "    },\n"
        "    \"dirty_writeback_lines\": {\n"
        "      \"coherence\": 2,\n"
        "      \"cache_replacement\": 0,\n"
        "      \"directory_replacement\": 0,\n"
        "      \"split_replacement\": 0,\n"
        "      \"software\": 0\n"
        "    },\n"
        "    \"false_invalidated_lines\": 0,\n"
        "    \"collateral_downgraded_lines\": 0,\n"
        "    \"line_directory_evictions\": 0,\n"
        "    \"region_directory_evictions\": 0,\n"
        "    \"peak_line_entries_live\": 1,\n"
        "    \"peak_region_entries_live\": 0,\n"
        "    \"split_line_allocations\": 0,\n"
        "    \"split_owner_transfers\": 0,\n"
        "    \"forwarded_lines\": 0,\n"
        "    \"permission_only_grants\": 0,\n"
        "    \"silent_evictions\": 0,\n"
        "    \"empty_probe_targets\": 0,\n"
        "    \"traffic_by_opcode\": {\n"
        "      \"GetS\": {\n"
        "        \"coherence\": {\n"
        "          \"messages\": 2,\n"
        "          \"control_bytes\": 20,\n"
        "          \"payload_bytes\": 0,\n"
        "          \"logical_bytes\": 20\n"
        "        },\n"
        "        \"cache_replacement\": {\n";
    const std::string end =
        "    \"traffic_by_link\": {\n"
        "      \"cache_to_directory\": {\n"
        "        \"messages\": 13,\n"
        "        \"control_bytes\": 130,\n"
        "        \"payload_bytes\": 128,\n"
        "        \"logical_bytes\": 258\n"
        "      },\n"
        "      \"directory_to_cache\": {\n"
        "        \"messages\": 11,\n"
        "        \"control_bytes\": 110,\n"
        "        \"payload_bytes\": 256,\n"
        "        \"logical_bytes\": 366\n"
        "      },\n"
        "      \"cache_to_cache\": {\n"
        "        \"messages\": 0,\n"
        "        \"control_bytes\": 0,\n"
        "        \"payload_bytes\": 0,\n"
        "        \"logical_bytes\": 0\n"
        "      },\n"
        "      \"directory_to_memory\": {\n"
        "        \"messages\": 6,\n"
        "        \"control_bytes\": 60,\n"
        "        \"payload_bytes\": 128,\n"
        "        \"logical_bytes\": 188\n"
        "      },\n"
        "      \"memory_to_directory\": {\n"
        "        \"messages\": 6,\n"
        "        \"control_bytes\": 60,\n"
        "        \"payload_bytes\": 256,\n"
        "        \"logical_bytes\": 316\n"
        "      }\n"
        "    }\n"
        "  },\n"
        "  \"model_only_counters\": {\n"
        "    \"data_miss_causes\": {\n"
        "      \"cold\": 2,\n"
        "      \"cache_replacement\": 0,\n"
        "      \"coherence\": 1,\n"
        "      \"false_invalidation\": 0,\n"
        "      \"directory_replacement\": 0,\n"
        "      \"split_replacement\": 0,\n"
        "      \"software\": 0\n"
        "    },\n"
        "    \"permission_miss_causes\": {\n"
        "      \"shared_grant\": 1,\n"
        "      \"coherence\": 0,\n"
        "      \"collateral_downgrade\": 0,\n"
        "      \"sharer_present\": 0,\n"
        "      \"region_sharer\": 0\n"
        "    },\n"
        "    \"bypass_eligible_lookups\": 0,\n"
        "    \"owner_region_lookups\": 0,\n"
        "    \"bypass\": {\n"
        "      \"bypassed_misses\": 0,\n"
        "      \"bypass_grants\": 0,\n"
        "      \"bypass_grants_refused\": 0,\n"
        "      \"bypass_revocations\": {\n"
        "        \"split\": 0,\n"
        "        \"region_replacement\": 0\n"
        "      },\n"
        "      \"bypass_stale_probes\": 0,\n"
        "      \"bypass_sweep_probes\": 0,\n"
        "      \"bypass_unseen_releases\": 0,\n"
        "      \"bypass_table_evictions\": 0\n"
        "    },\n"
        "    \"dual_variant\": {\n"
        "      \"line_entry_merges\": 0,\n"
        "      \"unmerged_single_sharer_victims\": 0,\n"
        "      \"merged_line_upgrades\": 0,\n"
        "      \"pool_peak_entries_live\": 0,\n"
        "      \"region_entries_evicted_by_splits\": 0,\n"
        "      \"line_entries_evicted_by_region_allocations\": 0\n"
        "    }\n"
        "  }\n"
        "}\n";
    const auto text = out.str();
    CHECK(text.compare(0, start.size(), start) == 0);
    CHECK(text.size() > end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0);
    // An RTL result is the same object with backend rtl, without the
    // model-only counters, and with an rtl object after the counters.
    const RtlRun rtl{1, 2, 3};
    std::ostringstream rtl_out;
    write_result_json(rtl_out, config, replayed, &rtl);
    auto rtl_expected = text;
    const auto model_only = rtl_expected.find(",\n  \"model_only_counters\"");
    rtl_expected.erase(model_only, rtl_expected.rfind("\n}") - model_only);
    const std::string backend = "\"backend\": \"model\"";
    rtl_expected.replace(rtl_expected.find(backend), backend.size(), "\"backend\": \"rtl\"");
    rtl_expected.replace(rtl_expected.rfind("\n}"), 2,
                         ",\n  \"rtl\": {\n    \"fairness_bound_cycles\": 1,\n    \"watchdog_cycles\": 2,\n"
                         "    \"simulation_seed\": 3\n  }\n}");
    CHECK(rtl_out.str() == rtl_expected);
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

// Hand-derived traffic from workloads/tests/README.md (Traffic), made before
// running the model. Each row is messages, control, payload and logical bytes;
// rows not listed and the four v4 scalars are 0.
void traffic_trace_replay() {
    struct Row {
        const char* path;
        std::uint64_t messages, control_bytes, payload_bytes, logical_bytes;
    };
    struct Case {
        const char* trace;
        const char* config;
        std::vector<Row> rows;
    };
    const std::vector<Case> cases{
        {"producer-consumer", "default", {
            {"traffic_by_opcode.GetS.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.GetM.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.GrantS.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.GrantM.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.ProbeS.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.ProbeI.coherence", 1, 10, 0, 10},
            {"traffic_by_opcode.ProbeData.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.ProbeDone.coherence", 3, 30, 0, 30},
            {"traffic_by_opcode.Commit.coherence", 4, 40, 0, 40},
            {"traffic_by_opcode.CommitAck.coherence", 4, 40, 0, 40},
            {"traffic_by_opcode.MemRead.coherence", 4, 40, 0, 40},
            {"traffic_by_opcode.MemWrite.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.MemData.coherence", 4, 40, 256, 296},
            {"traffic_by_opcode.MemAck.coherence", 2, 20, 0, 20},
            {"traffic_by_link.cache_to_directory", 13, 130, 128, 258},
            {"traffic_by_link.directory_to_cache", 11, 110, 256, 366},
            {"traffic_by_link.directory_to_memory", 6, 60, 128, 188},
            {"traffic_by_link.memory_to_directory", 6, 60, 256, 316}}},
        {"region-table-evict", "region-evict", {
            {"traffic_by_opcode.GetS.coherence", 4, 40, 0, 40},
            {"traffic_by_opcode.GetM.coherence", 1, 10, 0, 10},
            {"traffic_by_opcode.GrantS.coherence", 3, 30, 192, 222},
            {"traffic_by_opcode.GrantM.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.Commit.coherence", 5, 50, 0, 50},
            {"traffic_by_opcode.CommitAck.coherence", 5, 50, 0, 50},
            {"traffic_by_opcode.MemRead.coherence", 5, 50, 0, 50},
            {"traffic_by_opcode.MemData.coherence", 5, 50, 320, 370},
            {"traffic_by_opcode.ProbeI.directory_replacement", 2, 20, 0, 20},
            {"traffic_by_opcode.ProbeData.directory_replacement", 1, 10, 64, 74},
            {"traffic_by_opcode.ProbeDone.directory_replacement", 2, 20, 0, 20},
            {"traffic_by_opcode.MemWrite.directory_replacement", 1, 10, 64, 74},
            {"traffic_by_opcode.MemAck.directory_replacement", 1, 10, 0, 10},
            {"traffic_by_link.cache_to_directory", 13, 130, 64, 194},
            {"traffic_by_link.directory_to_cache", 12, 120, 320, 440},
            {"traffic_by_link.directory_to_memory", 6, 60, 64, 124},
            {"traffic_by_link.memory_to_directory", 6, 60, 320, 380}}},
        {"dual-split-victim", "dual-small-l", {
            {"traffic_by_opcode.GetS.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.GetM.coherence", 3, 30, 0, 30},
            {"traffic_by_opcode.GrantS.coherence", 1, 10, 64, 74},
            {"traffic_by_opcode.GrantM.coherence", 4, 40, 256, 296},
            {"traffic_by_opcode.ProbeS.coherence", 1, 10, 0, 10},
            {"traffic_by_opcode.ProbeI.coherence", 1, 10, 0, 10},
            {"traffic_by_opcode.ProbeData.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.ProbeDone.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.Commit.coherence", 5, 50, 0, 50},
            {"traffic_by_opcode.CommitAck.coherence", 5, 50, 0, 50},
            {"traffic_by_opcode.MemRead.coherence", 5, 50, 0, 50},
            {"traffic_by_opcode.MemWrite.coherence", 2, 20, 128, 148},
            {"traffic_by_opcode.MemData.coherence", 5, 50, 320, 370},
            {"traffic_by_opcode.MemAck.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.ProbeI.split_replacement", 1, 10, 0, 10},
            {"traffic_by_opcode.ProbeData.split_replacement", 1, 10, 64, 74},
            {"traffic_by_opcode.ProbeDone.split_replacement", 1, 10, 0, 10},
            {"traffic_by_opcode.MemWrite.split_replacement", 1, 10, 64, 74},
            {"traffic_by_opcode.MemAck.split_replacement", 1, 10, 0, 10},
            {"traffic_by_link.cache_to_directory", 16, 160, 192, 352},
            {"traffic_by_link.directory_to_cache", 13, 130, 320, 450},
            {"traffic_by_link.directory_to_memory", 8, 80, 192, 272},
            {"traffic_by_link.memory_to_directory", 8, 80, 320, 400}}},
        {"dual-release", "dual-one-slot", {
            {"traffic_by_opcode.GetS.coherence", 2, 20, 0, 20},
            {"traffic_by_opcode.GetM.coherence", 1, 10, 0, 10},
            {"traffic_by_opcode.GrantM.coherence", 3, 30, 192, 222},
            {"traffic_by_opcode.Commit.coherence", 3, 30, 0, 30},
            {"traffic_by_opcode.CommitAck.coherence", 3, 30, 0, 30},
            {"traffic_by_opcode.MemRead.coherence", 3, 30, 0, 30},
            {"traffic_by_opcode.MemData.coherence", 3, 30, 192, 222},
            {"traffic_by_opcode.PutM.cache_replacement", 1, 10, 64, 74},
            {"traffic_by_opcode.ReleaseAck.cache_replacement", 1, 10, 0, 10},
            {"traffic_by_opcode.MemWrite.cache_replacement", 1, 10, 64, 74},
            {"traffic_by_opcode.MemAck.cache_replacement", 1, 10, 0, 10},
            {"traffic_by_link.cache_to_directory", 7, 70, 64, 134},
            {"traffic_by_link.directory_to_cache", 7, 70, 192, 262},
            {"traffic_by_link.directory_to_memory", 4, 40, 64, 104},
            {"traffic_by_link.memory_to_directory", 4, 40, 192, 232}}},
    };
    for (const auto& test : cases) {
        std::ifstream config_file(config_path(test.config));
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        const auto result = replay(config, parse_trace(trace_file, config));
        const std::string context = std::string(test.trace) + " on " + test.config;
        std::map<std::string, std::uint64_t> expected;
        for (const auto& row : test.rows) {
            const std::string path = row.path;
            expected[path + ".messages"] = row.messages;
            expected[path + ".control_bytes"] = row.control_bytes;
            expected[path + ".payload_bytes"] = row.payload_bytes;
            expected[path + ".logical_bytes"] = row.logical_bytes;
        }
        std::size_t listed = 0;
        for (const auto& [path, value] : v4_counter_values(result.v4_counters)) {
            const auto found = expected.find(path);
            const auto want = found == expected.end() ? 0 : found->second;
            listed += found != expected.end();
            check(value == want, context + " " + path + ": expected " + std::to_string(want) +
                  ", got " + std::to_string(value));
        }
        check(listed == expected.size(), context + ": a listed row is not a result path");
        check_traffic_totals(config, result, context);
    }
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
    Metrics metrics(config);
    Checked run;
    std::vector<std::uint32_t> ids(config.agent_count);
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
    const auto replayed = replay(config, records);
    check(fields(replayed.counters) == fields(run.counters), "replay() disagrees");
    check(v4_counter_values(replayed.v4_counters) == v4_counter_values(metrics.v4_counters()),
          "replay() traffic disagrees");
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
    CHECK(run.states[2].caches[0].replacement.next_way[0] == 0);
    CHECK(first(run.steps[3], EventKind::PutS).line == L(0) && slot(3, 0).line == L(3));
    for (const auto step : {3, 4, 5, 6}) CHECK(run.states[step].caches[0].replacement.next_way[0] == 1);
    for (const auto step : {4, 5, 6}) CHECK(run.states[step].directory_replacement.next_way[0] == run.states[3].directory_replacement.next_way[0]);
    CHECK(slot(6, 2).state == CacheState::I);
    CHECK(count(run.steps[7], EventKind::PutS) == 0 && slot(7, 2).line == L(4));
    CHECK(run.states[7].caches[0].replacement.next_way[0] == 0);
    CHECK(first(run.steps[8], EventKind::PutS).line == L(3) && run.states[8].caches[0].replacement.next_way[0] == 1);
    CHECK(first(run.steps[9], EventKind::PutM).line == L(1) && run.states[9].caches[0].replacement.next_way[0] == 2);

    // Two cache holes, at slots 0 and 2, with the pointer at 1 (valid). The scan
    // starts at the pointer, so slot 2 wins; a scan from slot 0 would not.
    run = checked(geometry(3, 8), {
        read(0, 0, L(0)), read(0, 0, L(1)), read(0, 0, L(2)), read(0, 0, L(3)),
        write(0, 1, 3, L(3)), write(0, 1, 2, L(2)), read(0, 0, L(4))});
    CHECK(slot(5, 0).state == CacheState::I && slot(5, 1).state != CacheState::I);
    CHECK(slot(5, 2).state == CacheState::I && run.states[5].caches[0].replacement.next_way[0] == 1);
    CHECK(count(run.steps[6], EventKind::PutS) == 0 && slot(6, 2).line == L(4));
    CHECK(slot(6, 0).state == CacheState::I);

    // Directory: wrap and victim at the pointer; all holders invalidated.
    run = checked(geometry(4, 2), {
        read(0, 0, L(0)), read(0, 0, L(1)), read(0, 0, L(2)), read(0, 0, L(1)),
        read(0, 1, L(1)), read(0, 0, L(3)), read(0, 0, L(1), 8, 0)});
    CHECK(run.states[1].directory_replacement.next_way[0] == 0);
    CHECK(first(run.steps[2], EventKind::ProbeI).line == L(0) && run.states[2].directory[0].base == L(2));
    for (const auto step : {2, 3, 4}) CHECK(run.states[step].directory_replacement.next_way[0] == 1);
    CHECK(count(run.steps[5], EventKind::ProbeI) == 2 && run.states[5].directory[1].base == L(3));
    CHECK(run.states[5].directory_replacement.next_way[0] == 0 && run.states[6].directory[0].base == L(1));

    // Directory holes from releases: the scan takes the first invalid slot.
    run = checked(geometry(1, 3), {
        read(0, 0, L(0)), read(0, 1, L(1)), read(0, 1, L(2)), read(0, 1, L(3)), read(0, 1, L(4))});
    const auto& d = run.states[3].directory;
    CHECK(d[0].base == L(0) && d[1].valid && d[1].base == L(3) && !d[2].valid);
    CHECK(run.states[3].directory_replacement.next_way[0] == 2);
    CHECK(run.states[4].directory[2].base == L(4) && !run.states[4].directory[1].valid);
    CHECK(run.states[4].directory_replacement.next_way[0] == 0);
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

// Hand-derived counts from workloads/tests/README.md (Agents, sets and
// replacement), made before running the model, plus the events that show each
// victim and the probe order. Counter order is the shared diagnostics_v3 field order.
void sets_trace_replay() {
    struct Events {
        std::size_t seq;
        EventKind kind;
        std::vector<std::pair<std::uint32_t, std::uint64_t>> agent_lines; // Every such event, in order.
    };
    struct Case {
        const char* trace;
        const char* config;
        std::uint64_t accel_cache_lines; // 0 keeps the config's value.
        Counters expected;
        std::vector<Events> events;
    };
    const Events sharers{3, EventKind::ProbeI, {{0, 0x1000}, {1, 0x1000}, {3, 0x1000}}};
    const Events rr_cache{3, EventKind::PutS, {{0, 0x1000}}};
    const Events plru_cache{3, EventKind::PutS, {{0, 0x1100}}};
    const std::vector<Case> cases{
        {"three-sharers", "line-sets-a4", 0,
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, {3, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0}, {sharers}},
        {"three-sharers", "region-sets-a4", 0,
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, {3, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0}, {sharers}},
        {"three-sharers", "dual-sets-a4", 0,
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 2, {3, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1}, {sharers}},
        {"line-sets-conflict", "line-sets-rr", 0,
         {9, 0, 0, 1, 0, 8, 0, 8, 2, 8, 0, 0, {0, 2, 2, 0}, {0, 0, 0, 0}, 0, 0, 1, 0, 4, 0, 0, 0},
         {rr_cache, {8, EventKind::ProbeI, {{0, 0x1040}, {1, 0x1040}}}}},
        {"line-sets-conflict", "line-sets-plru", 0,
         {9, 0, 0, 2, 0, 7, 0, 7, 1, 7, 0, 0, {0, 1, 1, 0}, {0, 0, 0, 0}, 0, 0, 1, 0, 4, 0, 0, 0},
         {plru_cache, {8, EventKind::ProbeI, {{0, 0x1140}}}}},
        {"region-sets-conflict", "region-sets-rr", 0,
         {9, 0, 0, 1, 0, 8, 0, 8, 2, 8, 0, 0, {0, 2, 2, 0}, {0, 0, 0, 0}, 0, 0, 0, 1, 0, 4, 0, 0},
         {rr_cache, {8, EventKind::ProbeI, {{1, 0x1300}}},
          {8, EventKind::Invalidate, {{1, 0x1300}, {1, 0x1340}}}}},
        {"region-sets-conflict", "region-sets-plru", 0,
         {9, 0, 0, 2, 0, 7, 0, 7, 1, 7, 0, 0, {0, 1, 1, 0}, {0, 0, 0, 0}, 0, 0, 0, 1, 0, 4, 0, 0},
         {plru_cache, {8, EventKind::ProbeI, {{0, 0x1500}}}}},
        {"dual-sets-conflict", "dual-sets-rr", 0,
         {13, 0, 0, 1, 0, 12, 0, 12, 2, 12, 0, 0, {0, 2, 2, 2}, {0, 0, 0, 0}, 0, 0, 1, 1, 2, 4, 3, 0},
         {rr_cache, {8, EventKind::ProbeI, {{1, 0x1300}, {1, 0x1340}}},
          {12, EventKind::ProbeI, {{0, 0x1080}, {1, 0x1080}}}}},
        {"dual-sets-conflict", "dual-sets-plru", 0,
         {13, 0, 0, 2, 0, 11, 0, 11, 1, 11, 0, 0, {0, 1, 1, 1}, {0, 0, 0, 0}, 0, 0, 1, 1, 2, 4, 3, 0},
         {plru_cache, {8, EventKind::ProbeI, {{0, 0x1540}}}, {12, EventKind::ProbeI, {{1, 0x1280}}}}},
        {"cache-sizes", "line-cache-sizes", 0,
         {8, 0, 0, 1, 0, 7, 0, 7, 2, 7, 0, 0, {0, 2, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 3, 0, 0, 0},
         {{7, EventKind::ReadHit, {{1, 0x1000}}}}},
        // The same trace with equal cache sizes: the accel repeats the CPU's misses.
        {"cache-sizes", "line-cache-sizes", 2,
         {8, 0, 0, 0, 0, 8, 0, 8, 4, 8, 0, 0, {0, 4, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 3, 0, 0, 0},
         {{6, EventKind::PutS, {{1, 0x1000}}}, {7, EventKind::PutS, {{1, 0x1040}}}}},
    };
    for (const auto& test : cases) {
        std::ifstream config_file(config_path(test.config));
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        auto config = parse_config(config_file);
        if (test.accel_cache_lines != 0) config.accel_cache_lines = test.accel_cache_lines;
        const auto records = parse_trace(trace_file, config);
        const std::string context = std::string(test.trace) + " on " + test.config +
            (test.accel_cache_lines != 0 ? " with accel_cache_lines " + std::to_string(test.accel_cache_lines) : "");
        CoherenceModel model(config);
        ByteScoreboard board(config);
        Metrics metrics(config);
        std::vector<StepResult> steps;
        for (const auto& record : records) {
            steps.push_back(model.apply(record));
            board.observe(record, steps.back(), model.snapshot());
            metrics.observe(steps.back());
        }
        const auto actual = counter_values(metrics.counters());
        const auto expected = counter_values(test.expected);
        CHECK(actual.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            check(actual[i] == expected[i], context + " " + expected[i].first + ": expected " +
                  std::to_string(expected[i].second) + ", got " + std::to_string(actual[i].second));
        const auto replayed = replay(config, records);
        CHECK(fields(replayed.counters) == fields(metrics.counters()));
        check_traffic_totals(config, replayed, context);
        for (const auto& want : test.events) {
            std::vector<std::pair<std::uint32_t, std::uint64_t>> got;
            for (const auto& e : steps.at(want.seq).events)
                if (e.kind == want.kind) got.emplace_back(e.agent, e.line);
            check(got == want.agent_lines, context + ": events of seq " + std::to_string(want.seq));
        }
        if (config.mode == Mode::Line) checked(config, records); // Also the line-mode event order.
    }
}

// Hand-derived counts from workloads/tests/README.md (Protocol options), made
// before running the model. A traffic row is messages and payload bytes; control
// bytes are 10 per message. Counters and traffic entries not listed are 0.
void option_trace_replay() {
    struct Row {
        const char* path;
        std::uint64_t messages, payload_bytes;
    };
    struct Case {
        const char* trace;
        const char* config;
        bool exclusive; // Sets read_grant: exclusive in code.
        Counters expected;
        std::uint64_t forwarded, permission_only, silent, empty_probes;
        std::vector<Row> rows;
    };
    const std::vector<Row> forward_rows{
        {"traffic_by_opcode.GetS.coherence", 1, 0}, {"traffic_by_opcode.GetM.coherence", 2, 0},
        {"traffic_by_opcode.GrantM.coherence", 1, 64}, {"traffic_by_opcode.ProbeS.coherence", 1, 0},
        {"traffic_by_opcode.ProbeI.coherence", 1, 0}, {"traffic_by_opcode.ProbeData.coherence", 1, 64},
        {"traffic_by_opcode.ProbeDone.coherence", 2, 0}, {"traffic_by_opcode.FwdData.coherence", 2, 128},
        {"traffic_by_opcode.Commit.coherence", 3, 0}, {"traffic_by_opcode.CommitAck.coherence", 3, 0},
        {"traffic_by_opcode.MemRead.coherence", 1, 0}, {"traffic_by_opcode.MemData.coherence", 1, 64},
        {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
        {"traffic_by_link.cache_to_directory", 9, 64}, {"traffic_by_link.directory_to_cache", 6, 64},
        {"traffic_by_link.cache_to_cache", 2, 128}, {"traffic_by_link.directory_to_memory", 2, 64},
        {"traffic_by_link.memory_to_directory", 2, 64}};
    // forward-scope in line mode with read_grant exclusive and in dual mode:
    // D's clean M holder is probed but does not forward.
    const std::vector<Row> clean_holder_rows{
        {"traffic_by_opcode.GetS.coherence", 3, 0}, {"traffic_by_opcode.GetM.coherence", 3, 0},
        {"traffic_by_opcode.GrantS.coherence", 1, 64}, {"traffic_by_opcode.GrantM.coherence", 4, 256},
        {"traffic_by_opcode.ProbeS.coherence", 2, 0}, {"traffic_by_opcode.ProbeData.coherence", 1, 64},
        {"traffic_by_opcode.ProbeDone.coherence", 2, 0}, {"traffic_by_opcode.FwdData.coherence", 1, 64},
        {"traffic_by_opcode.Commit.coherence", 6, 0}, {"traffic_by_opcode.CommitAck.coherence", 6, 0},
        {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
        {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
        {"traffic_by_link.cache_to_directory", 15, 64}, {"traffic_by_link.directory_to_cache", 13, 320},
        {"traffic_by_link.cache_to_cache", 1, 64}, {"traffic_by_link.directory_to_memory", 6, 64},
        {"traffic_by_link.memory_to_directory", 6, 320}};
    const std::vector<Row> silent_rows{
        {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.GetM.coherence", 2, 0},
        {"traffic_by_opcode.GrantS.coherence", 4, 256}, {"traffic_by_opcode.GrantM.coherence", 2, 128},
        {"traffic_by_opcode.ProbeI.coherence", 1, 0}, {"traffic_by_opcode.ProbeDone.coherence", 1, 0},
        {"traffic_by_opcode.Commit.coherence", 6, 0}, {"traffic_by_opcode.CommitAck.coherence", 6, 0},
        {"traffic_by_opcode.MemRead.coherence", 6, 0}, {"traffic_by_opcode.MemData.coherence", 6, 384},
        {"traffic_by_opcode.PutM.cache_replacement", 1, 64},
        {"traffic_by_opcode.ReleaseAck.cache_replacement", 1, 0},
        {"traffic_by_opcode.MemWrite.cache_replacement", 1, 64},
        {"traffic_by_opcode.MemAck.cache_replacement", 1, 0},
        {"traffic_by_link.cache_to_directory", 14, 64}, {"traffic_by_link.directory_to_cache", 14, 384},
        {"traffic_by_link.directory_to_memory", 7, 64}, {"traffic_by_link.memory_to_directory", 7, 384}};
    // silent-then-write: only the GrantS/GrantM split differs between modes
    // (dual grants the first three reads as M); no Upgrade is sent.
    const auto silent_write_rows = [](std::uint64_t grant_s, std::uint64_t grant_m) {
        return std::vector<Row>{
            {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.GetM.coherence", 1, 0},
            {"traffic_by_opcode.GrantS.coherence", grant_s, 64 * grant_s},
            {"traffic_by_opcode.GrantM.coherence", grant_m, 64 * grant_m},
            {"traffic_by_opcode.ProbeS.coherence", 1, 0}, {"traffic_by_opcode.ProbeData.coherence", 1, 64},
            {"traffic_by_opcode.ProbeDone.coherence", 1, 0},
            {"traffic_by_opcode.Commit.coherence", 5, 0}, {"traffic_by_opcode.CommitAck.coherence", 5, 0},
            {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
            {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
            {"traffic_by_link.cache_to_directory", 12, 64}, {"traffic_by_link.directory_to_cache", 11, 320},
            {"traffic_by_link.directory_to_memory", 6, 64}, {"traffic_by_link.memory_to_directory", 6, 320}};
    };
    // upgrade-touch: dual grants seq 5 as M; on the 2-way config seq 5 also
    // releases B from the CPU and replaces B's line entry.
    const auto upgrade_touch_rows = [](std::uint64_t grant_s, std::uint64_t grant_m, bool replaced) {
        const std::uint64_t r = replaced ? 1 : 0;
        std::vector<Row> rows{
            {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.GetM.coherence", 2, 0},
            {"traffic_by_opcode.Upgrade.coherence", 1, 0},
            {"traffic_by_opcode.GrantS.coherence", grant_s, 64 * grant_s},
            {"traffic_by_opcode.GrantM.coherence", grant_m, 64 * (grant_m - 1)},
            {"traffic_by_opcode.ProbeS.coherence", 3, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 3, 192}, {"traffic_by_opcode.ProbeDone.coherence", 4, 0},
            {"traffic_by_opcode.Commit.coherence", 7, 0}, {"traffic_by_opcode.CommitAck.coherence", 7, 0},
            {"traffic_by_opcode.MemRead.coherence", 6, 0}, {"traffic_by_opcode.MemData.coherence", 6, 384},
            {"traffic_by_opcode.MemWrite.coherence", 3, 192}, {"traffic_by_opcode.MemAck.coherence", 3, 0},
            {"traffic_by_link.cache_to_directory", 21 + 2 * r, 192},
            {"traffic_by_link.directory_to_cache", 18 + 2 * r, 384},
            {"traffic_by_link.directory_to_memory", 9, 192}, {"traffic_by_link.memory_to_directory", 9, 384}};
        if (replaced)
            rows.insert(rows.end(), {{"traffic_by_opcode.PutS.cache_replacement", 1, 0},
                                     {"traffic_by_opcode.ReleaseAck.cache_replacement", 1, 0},
                                     {"traffic_by_opcode.ProbeI.directory_replacement", 1, 0},
                                     {"traffic_by_opcode.ProbeDone.directory_replacement", 1, 0}});
        return rows;
    };
    const std::vector<Case> cases{
        {"forward", "line-forward", false,
         {1, 2, 0, 0, 0, 3, 0, 3, 0, 1, 1, 1, {1, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0},
         2, 0, 0, 0, forward_rows},
        {"forward", "region-forward", false,
         {1, 2, 0, 0, 0, 3, 0, 3, 0, 1, 1, 1, {1, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 0, 1, 0, 0},
         2, 0, 0, 0, forward_rows},
        {"forward", "dual-forward", false,
         {1, 2, 0, 0, 0, 3, 0, 3, 0, 1, 1, 1, {1, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1},
         2, 0, 0, 0, forward_rows},
        {"forward-scope", "line-forward", false,
         {3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 1, 1, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 4, 0, 0, 0},
         1, 0, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 3, 0}, {"traffic_by_opcode.GetM.coherence", 3, 0},
            {"traffic_by_opcode.GrantS.coherence", 2, 128}, {"traffic_by_opcode.GrantM.coherence", 3, 192},
            {"traffic_by_opcode.ProbeS.coherence", 1, 0}, {"traffic_by_opcode.ProbeData.coherence", 1, 64},
            {"traffic_by_opcode.ProbeDone.coherence", 1, 0}, {"traffic_by_opcode.FwdData.coherence", 1, 64},
            {"traffic_by_opcode.Commit.coherence", 6, 0}, {"traffic_by_opcode.CommitAck.coherence", 6, 0},
            {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
            {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
            {"traffic_by_link.cache_to_directory", 14, 64}, {"traffic_by_link.directory_to_cache", 12, 320},
            {"traffic_by_link.cache_to_cache", 1, 64}, {"traffic_by_link.directory_to_memory", 6, 64},
            {"traffic_by_link.memory_to_directory", 6, 320}}},
        {"forward-scope", "line-forward", true,
         {3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 1, 2, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 4, 0, 0, 0},
         1, 0, 0, 0, clean_holder_rows},
        {"forward-scope", "region-forward", false,
         {3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 3, 6, {1, 0, 0, 0}, {3, 0, 0, 0}, 1, 4, 0, 0, 0, 1, 0, 0},
         1, 0, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 3, 0}, {"traffic_by_opcode.GetM.coherence", 3, 0},
            {"traffic_by_opcode.GrantS.coherence", 2, 128}, {"traffic_by_opcode.GrantM.coherence", 3, 192},
            {"traffic_by_opcode.ProbeS.coherence", 2, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 3, 192}, {"traffic_by_opcode.ProbeDone.coherence", 3, 0},
            {"traffic_by_opcode.FwdData.coherence", 1, 64},
            {"traffic_by_opcode.Commit.coherence", 6, 0}, {"traffic_by_opcode.CommitAck.coherence", 6, 0},
            {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
            {"traffic_by_opcode.MemWrite.coherence", 3, 192}, {"traffic_by_opcode.MemAck.coherence", 3, 0},
            {"traffic_by_link.cache_to_directory", 18, 192}, {"traffic_by_link.directory_to_cache", 14, 320},
            {"traffic_by_link.cache_to_cache", 1, 64}, {"traffic_by_link.directory_to_memory", 8, 192},
            {"traffic_by_link.memory_to_directory", 8, 320}}},
        {"forward-scope", "dual-forward", false,
         {3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 1, 2, {0, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 2, 1, 2, 2},
         1, 0, 0, 0, clean_holder_rows},
        {"region-getm-fwd", "region-forward", false,
         {2, 3, 0, 0, 0, 5, 0, 5, 0, 4, 2, 1, {2, 0, 0, 0}, {2, 0, 0, 0}, 1, 1, 0, 0, 0, 1, 0, 0},
         1, 0, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 2, 0}, {"traffic_by_opcode.GetM.coherence", 3, 0},
            {"traffic_by_opcode.GrantS.coherence", 2, 128}, {"traffic_by_opcode.GrantM.coherence", 2, 128},
            {"traffic_by_opcode.ProbeS.coherence", 1, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 2, 128}, {"traffic_by_opcode.ProbeDone.coherence", 2, 0},
            {"traffic_by_opcode.FwdData.coherence", 1, 64},
            {"traffic_by_opcode.Commit.coherence", 5, 0}, {"traffic_by_opcode.CommitAck.coherence", 5, 0},
            {"traffic_by_opcode.MemRead.coherence", 4, 0}, {"traffic_by_opcode.MemData.coherence", 4, 256},
            {"traffic_by_opcode.MemWrite.coherence", 2, 128}, {"traffic_by_opcode.MemAck.coherence", 2, 0},
            {"traffic_by_link.cache_to_directory", 14, 128}, {"traffic_by_link.directory_to_cache", 11, 256},
            {"traffic_by_link.cache_to_cache", 1, 64}, {"traffic_by_link.directory_to_memory", 6, 128},
            {"traffic_by_link.memory_to_directory", 6, 256}}},
        {"region-fwd-above", "region-forward", false,
         {3, 5, 0, 0, 1, 6, 1, 7, 0, 5, 4, 3, {3, 0, 0, 0}, {4, 0, 0, 0}, 2, 2, 0, 0, 0, 1, 0, 0},
         2, 0, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 3, 0}, {"traffic_by_opcode.GetM.coherence", 4, 0},
            {"traffic_by_opcode.GrantS.coherence", 2, 128}, {"traffic_by_opcode.GrantM.coherence", 3, 192},
            {"traffic_by_opcode.ProbeS.coherence", 2, 0}, {"traffic_by_opcode.ProbeI.coherence", 2, 0},
            {"traffic_by_opcode.ProbeData.coherence", 4, 256}, {"traffic_by_opcode.ProbeDone.coherence", 4, 0},
            {"traffic_by_opcode.FwdData.coherence", 2, 128},
            {"traffic_by_opcode.Commit.coherence", 7, 0}, {"traffic_by_opcode.CommitAck.coherence", 7, 0},
            {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
            {"traffic_by_opcode.MemWrite.coherence", 4, 256}, {"traffic_by_opcode.MemAck.coherence", 4, 0},
            {"traffic_by_link.cache_to_directory", 22, 256}, {"traffic_by_link.directory_to_cache", 16, 320},
            {"traffic_by_link.cache_to_cache", 2, 128}, {"traffic_by_link.directory_to_memory", 9, 256},
            {"traffic_by_link.memory_to_directory", 9, 320}}},
        {"upgrade", "line-permission", false,
         {4, 2, 0, 0, 0, 4, 2, 6, 0, 4, 1, 1, {1, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 2, 0, 0, 0},
         0, 2, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.Upgrade.coherence", 2, 0},
            {"traffic_by_opcode.GrantS.coherence", 4, 256}, {"traffic_by_opcode.GrantM.coherence", 2, 0},
            {"traffic_by_opcode.ProbeS.coherence", 1, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 1, 64}, {"traffic_by_opcode.ProbeDone.coherence", 2, 0},
            {"traffic_by_opcode.Commit.coherence", 6, 0}, {"traffic_by_opcode.CommitAck.coherence", 6, 0},
            {"traffic_by_opcode.MemRead.coherence", 4, 0}, {"traffic_by_opcode.MemData.coherence", 4, 256},
            {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
            {"traffic_by_link.cache_to_directory", 15, 64}, {"traffic_by_link.directory_to_cache", 14, 256},
            {"traffic_by_link.directory_to_memory", 5, 64}, {"traffic_by_link.memory_to_directory", 5, 256}}},
        {"upgrade", "region-permission", false,
         {4, 2, 0, 0, 1, 4, 1, 5, 0, 4, 2, 2, {1, 0, 0, 0}, {2, 0, 0, 0}, 0, 1, 0, 0, 0, 1, 0, 0},
         0, 1, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.Upgrade.coherence", 1, 0},
            {"traffic_by_opcode.GrantS.coherence", 4, 256}, {"traffic_by_opcode.GrantM.coherence", 1, 0},
            {"traffic_by_opcode.ProbeS.coherence", 1, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 2, 128}, {"traffic_by_opcode.ProbeDone.coherence", 2, 0},
            {"traffic_by_opcode.Commit.coherence", 5, 0}, {"traffic_by_opcode.CommitAck.coherence", 5, 0},
            {"traffic_by_opcode.MemRead.coherence", 4, 0}, {"traffic_by_opcode.MemData.coherence", 4, 256},
            {"traffic_by_opcode.MemWrite.coherence", 2, 128}, {"traffic_by_opcode.MemAck.coherence", 2, 0},
            {"traffic_by_link.cache_to_directory", 14, 128}, {"traffic_by_link.directory_to_cache", 12, 256},
            {"traffic_by_link.directory_to_memory", 6, 128}, {"traffic_by_link.memory_to_directory", 6, 256}}},
        {"upgrade", "dual-permission", false,
         {4, 2, 0, 0, 1, 4, 1, 5, 0, 4, 1, 2, {1, 0, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 1, 1, 1},
         0, 1, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.Upgrade.coherence", 1, 0},
            {"traffic_by_opcode.GrantS.coherence", 2, 128}, {"traffic_by_opcode.GrantM.coherence", 3, 128},
            {"traffic_by_opcode.ProbeS.coherence", 2, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 1, 64}, {"traffic_by_opcode.ProbeDone.coherence", 3, 0},
            {"traffic_by_opcode.Commit.coherence", 5, 0}, {"traffic_by_opcode.CommitAck.coherence", 5, 0},
            {"traffic_by_opcode.MemRead.coherence", 4, 0}, {"traffic_by_opcode.MemData.coherence", 4, 256},
            {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
            {"traffic_by_link.cache_to_directory", 14, 64}, {"traffic_by_link.directory_to_cache", 13, 256},
            {"traffic_by_link.directory_to_memory", 5, 64}, {"traffic_by_link.memory_to_directory", 5, 256}}},
        {"upgrade-touch", "line-permission", false,
         {4, 3, 0, 0, 0, 6, 1, 7, 0, 6, 3, 3, {1, 0, 0, 0}, {3, 0, 0, 0}, 0, 0, 0, 0, 3, 0, 0, 0},
         0, 1, 0, 0, upgrade_touch_rows(4, 3, false)},
        {"upgrade-touch", "region-permission", false,
         {4, 3, 0, 0, 0, 6, 1, 7, 0, 6, 3, 3, {1, 0, 0, 0}, {3, 0, 0, 0}, 0, 0, 0, 0, 0, 3, 0, 0},
         0, 1, 0, 0, upgrade_touch_rows(4, 3, false)},
        {"upgrade-touch", "dual-permission", false,
         {4, 3, 0, 0, 0, 6, 1, 7, 0, 6, 3, 3, {1, 0, 0, 0}, {3, 0, 0, 0}, 0, 0, 0, 0, 2, 2, 2, 2},
         0, 1, 0, 0, upgrade_touch_rows(3, 4, false)},
        {"upgrade-touch", "line-sets-plru-perm", false,
         {4, 3, 0, 0, 0, 6, 1, 7, 1, 6, 3, 3, {1, 1, 1, 0}, {3, 0, 0, 0}, 0, 0, 1, 0, 2, 0, 0, 0},
         0, 1, 0, 0, upgrade_touch_rows(4, 3, true)},
        {"dual-upgrade-touch", "dual-sets-plru-perm", false,
         {5, 3, 0, 0, 0, 7, 1, 8, 0, 7, 2, 1, {1, 0, 3, 0}, {1, 0, 1, 0}, 0, 0, 0, 2, 1, 2, 1, 1},
         0, 1, 0, 0, {
            {"traffic_by_opcode.GetS.coherence", 5, 0}, {"traffic_by_opcode.GetM.coherence", 2, 0},
            {"traffic_by_opcode.Upgrade.coherence", 1, 0},
            {"traffic_by_opcode.GrantS.coherence", 1, 64}, {"traffic_by_opcode.GrantM.coherence", 7, 384},
            {"traffic_by_opcode.ProbeS.coherence", 1, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 1, 64}, {"traffic_by_opcode.ProbeDone.coherence", 2, 0},
            {"traffic_by_opcode.Commit.coherence", 8, 0}, {"traffic_by_opcode.CommitAck.coherence", 8, 0},
            {"traffic_by_opcode.MemRead.coherence", 7, 0}, {"traffic_by_opcode.MemData.coherence", 7, 448},
            {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
            {"traffic_by_opcode.ProbeI.directory_replacement", 3, 0},
            {"traffic_by_opcode.ProbeData.directory_replacement", 1, 64},
            {"traffic_by_opcode.ProbeDone.directory_replacement", 3, 0},
            {"traffic_by_opcode.MemWrite.directory_replacement", 1, 64},
            {"traffic_by_opcode.MemAck.directory_replacement", 1, 0},
            {"traffic_by_link.cache_to_directory", 23, 128}, {"traffic_by_link.directory_to_cache", 21, 448},
            {"traffic_by_link.directory_to_memory", 9, 128}, {"traffic_by_link.memory_to_directory", 9, 448}}},
        {"silent-then-write", "line-silent-perm", false,
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, {0, 2, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 3, 0, 0, 0},
         0, 0, 2, 0, silent_write_rows(4, 1)},
        {"silent-then-write", "region-silent-perm", false,
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, {0, 2, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 0, 3, 0, 0},
         0, 0, 2, 0, silent_write_rows(4, 1)},
        {"silent-then-write", "dual-silent-perm", false,
         {4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, {0, 2, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 3, 1, 1},
         0, 0, 2, 0, silent_write_rows(1, 4)},
        {"dual-upgrade-stale", "dual-silent-perm", false,
         {5, 1, 0, 0, 0, 5, 1, 6, 0, 5, 1, 2, {0, 2, 0, 0}, {1, 0, 0, 0}, 0, 0, 0, 0, 1, 2, 1, 1},
         0, 1, 2, 1, {
            {"traffic_by_opcode.GetS.coherence", 5, 0}, {"traffic_by_opcode.Upgrade.coherence", 1, 0},
            {"traffic_by_opcode.GrantS.coherence", 2, 128}, {"traffic_by_opcode.GrantM.coherence", 4, 192},
            {"traffic_by_opcode.ProbeS.coherence", 2, 0}, {"traffic_by_opcode.ProbeI.coherence", 1, 0},
            {"traffic_by_opcode.ProbeData.coherence", 1, 64}, {"traffic_by_opcode.ProbeDone.coherence", 3, 0},
            {"traffic_by_opcode.Commit.coherence", 6, 0}, {"traffic_by_opcode.CommitAck.coherence", 6, 0},
            {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
            {"traffic_by_opcode.MemWrite.coherence", 1, 64}, {"traffic_by_opcode.MemAck.coherence", 1, 0},
            {"traffic_by_link.cache_to_directory", 16, 64}, {"traffic_by_link.directory_to_cache", 15, 320},
            {"traffic_by_link.directory_to_memory", 6, 64}, {"traffic_by_link.memory_to_directory", 6, 320}}},
        {"silent", "line-silent", false,
         {4, 2, 0, 0, 0, 5, 1, 6, 1, 6, 1, 0, {0, 2, 0, 0}, {0, 1, 0, 0}, 0, 0, 0, 0, 3, 0, 0, 0},
         0, 0, 1, 1, silent_rows},
        {"silent", "region-silent", false,
         {4, 2, 0, 0, 0, 5, 1, 6, 1, 6, 1, 0, {0, 2, 0, 0}, {0, 1, 0, 0}, 0, 0, 0, 0, 0, 3, 0, 0},
         0, 0, 1, 1, silent_rows},
        {"silent", "dual-silent", false,
         {4, 2, 0, 0, 1, 5, 0, 5, 1, 5, 1, 0, {0, 2, 0, 0}, {0, 1, 0, 0}, 0, 0, 0, 0, 1, 3, 1, 1},
         0, 0, 1, 1, {
            {"traffic_by_opcode.GetS.coherence", 4, 0}, {"traffic_by_opcode.GetM.coherence", 1, 0},
            {"traffic_by_opcode.GrantM.coherence", 5, 320},
            {"traffic_by_opcode.ProbeI.coherence", 1, 0}, {"traffic_by_opcode.ProbeDone.coherence", 1, 0},
            {"traffic_by_opcode.Commit.coherence", 5, 0}, {"traffic_by_opcode.CommitAck.coherence", 5, 0},
            {"traffic_by_opcode.MemRead.coherence", 5, 0}, {"traffic_by_opcode.MemData.coherence", 5, 320},
            {"traffic_by_opcode.PutM.cache_replacement", 1, 64},
            {"traffic_by_opcode.ReleaseAck.cache_replacement", 1, 0},
            {"traffic_by_opcode.MemWrite.cache_replacement", 1, 64},
            {"traffic_by_opcode.MemAck.cache_replacement", 1, 0},
            {"traffic_by_link.cache_to_directory", 12, 64}, {"traffic_by_link.directory_to_cache", 12, 320},
            {"traffic_by_link.directory_to_memory", 6, 64}, {"traffic_by_link.memory_to_directory", 6, 320}}},
    };
    const auto load = [](const char* trace, const char* config_name) {
        std::ifstream config_file(config_path(config_name));
        std::ifstream trace_file(std::string("workloads/tests/") + trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        return std::make_pair(config, parse_trace(trace_file, config));
    };
    for (const auto& test : cases) {
        auto [config, records] = load(test.trace, test.config);
        if (test.exclusive) config.read_grant = ReadGrant::Exclusive;
        const auto result = replay(config, records);
        const std::string context = std::string(test.trace) + " on " + test.config +
                                    (test.exclusive ? " with read_grant exclusive" : "");
        const auto actual = counter_values(result.counters);
        const auto expected = counter_values(test.expected);
        for (std::size_t i = 0; i < expected.size(); ++i)
            check(actual[i] == expected[i], context + " " + expected[i].first + ": expected " +
                  std::to_string(expected[i].second) + ", got " + std::to_string(actual[i].second));
        std::map<std::string, std::uint64_t> wanted{
            {"forwarded_lines", test.forwarded}, {"permission_only_grants", test.permission_only},
            {"silent_evictions", test.silent}, {"empty_probe_targets", test.empty_probes}};
        for (const auto& row : test.rows) {
            const std::string path = row.path;
            wanted[path + ".messages"] = row.messages;
            wanted[path + ".control_bytes"] = 10 * row.messages;
            wanted[path + ".payload_bytes"] = row.payload_bytes;
            wanted[path + ".logical_bytes"] = 10 * row.messages + row.payload_bytes;
        }
        std::size_t listed = 0;
        for (const auto& [path, value] : v4_counter_values(result.v4_counters)) {
            const auto found = wanted.find(path);
            const auto want = found == wanted.end() ? 0 : found->second;
            listed += found != wanted.end();
            check(value == want, context + " " + path + ": expected " + std::to_string(want) +
                  ", got " + std::to_string(value));
        }
        check(listed == wanted.size(), context + ": a listed row is not a result path");
        check_traffic_totals(config, result, context);
    }

    // Message order of the line-mode cases (docs/protocol.md): a forwarded GetM
    // sends no ProbeData; a forwarded GetS sends FwdData, then the same line to
    // memory; neither has a grant or a memory read. An Upgrade reads no memory.
    // A silent eviction sends nothing, and the later probe finds nothing.
    const auto steps = [&](const char* trace, const char* config_name) {
        const auto [config, records] = load(trace, config_name);
        CoherenceModel model(config);
        std::vector<StepResult> result;
        for (const auto& record : records) result.push_back(model.apply(record));
        return result;
    };
    const auto kinds = [](const StepResult& step) {
        std::vector<EventKind> list;
        for (const auto& e : step.events) list.push_back(e.kind);
        return list;
    };
    using K = EventKind;
    const auto forward = steps("forward", "line-forward");
    CHECK((kinds(forward[1]) == std::vector<K>{K::DataMiss, K::GetM, K::ProbeI, K::FwdData, K::Invalidate,
                                               K::ProbeDone, K::Commit, K::CommitAck}));
    CHECK((kinds(forward[2]) == std::vector<K>{K::DataMiss, K::GetS, K::ProbeS, K::FwdData, K::ProbeData,
                                               K::DirtyWriteback, K::MemWrite, K::MemAck, K::Downgrade,
                                               K::ProbeDone, K::Commit, K::CommitAck}));
    CHECK(forward[1].events[3].agent == 0 && forward[1].events[3].transaction->requester == 1);
    CHECK(forward[1].events[5].forwarded && forward[2].events[9].forwarded);
    // The clean holder of D answers without forwarding.
    const auto scope = steps("forward-scope", "region-forward");
    CHECK(scope[5].events.back().kind == K::CommitAck && count(scope[5], K::FwdData) == 0);
    CHECK(!first(scope[5], K::ProbeDone).forwarded && count(scope[5], K::MemRead) == 1);
    const auto upgrade = steps("upgrade", "line-permission");
    CHECK((kinds(upgrade[3]) == std::vector<K>{K::PermissionMiss, K::Upgrade, K::ProbeI, K::Invalidate,
                                               K::ProbeDone, K::GrantM, K::Commit, K::CommitAck}));
    CHECK(first(upgrade[3], K::GrantM).data_source == DataSource::None);
    const auto silent = steps("silent", "line-silent");
    CHECK((kinds(silent[2]) == std::vector<K>{K::DataMiss, K::SilentEviction, K::Invalidate, K::GetS,
                                              K::DirectoryAllocate, K::MemRead, K::MemData, K::GrantS,
                                              K::Commit, K::CommitAck}));
    CHECK(!silent[2].events[1].transaction && silent[2].events[2].cause == Cause::CacheReplacement);
    CHECK((kinds(silent[3]) == std::vector<K>{K::DataMiss, K::GetM, K::ProbeI, K::ProbeDone, K::MemRead,
                                              K::MemData, K::GrantM, K::Commit, K::CommitAck}));
    CHECK(silent[3].events[3].empty_probe && silent[3].events[3].agent == 0);

    // Covering registration: after seq 2 the CPU's stale registration is legal
    // with silent and breaks the notify-only rules.
    for (const auto& [config_name, error] : std::vector<std::pair<const char*, const char*>>{
             {"line-silent", "registered agent has no cached line"},
             {"region-silent", "registered agent has no cached line"},
             {"dual-silent", "present line is not held by its owner"}}) {
        auto [config, records] = load("silent", config_name);
        CoherenceModel model(config);
        for (std::size_t i = 0; i < 3; ++i) model.apply(records[i]);
        validate_snapshot(config, model.snapshot());
        config.clean_eviction = CleanEviction::Notify;
        const auto stale = model.snapshot(); // Structured bindings cannot be captured in C++17.
        const auto notify = config;
        rejects<ModelError>([&] { validate_snapshot(notify, stale); }, error);
    }
}

// Hand-derived counts from workloads/tests/README.md (Software mode), made
// before running the model. Every message has cause software; counters and
// traffic entries not listed are 0.
void software_trace_replay() {
    struct Row {
        const char* path;
        std::uint64_t messages, control_bytes, payload_bytes, logical_bytes;
    };
    struct Case {
        const char* trace;
        const char* config;
        Counters expected;
        std::uint64_t invalidated_software, flushed;
        std::vector<Row> rows;
    };
    const std::vector<Case> cases{
        {"producer-consumer", "software-default",
         {3, 2, 2, 1, 1, 3, 0, 0, 0, 3, 2, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 0, 0, 0}, 1, 2, {
            {"traffic_by_opcode.MemRead.software", 3, 30, 0, 30},
            {"traffic_by_opcode.MemData.software", 3, 30, 192, 222},
            {"traffic_by_opcode.MemWrite.software", 2, 20, 128, 148},
            {"traffic_by_opcode.MemAck.software", 2, 20, 0, 20},
            {"traffic_by_link.directory_to_memory", 5, 50, 128, 178},
            {"traffic_by_link.memory_to_directory", 5, 50, 192, 242}}},
        {"software-handoff", "software-default",
         {4, 1, 1, 1, 0, 4, 0, 0, 0, 4, 1, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 0, 0, 0}, 1, 1, {
            {"traffic_by_opcode.MemRead.software", 4, 40, 0, 40},
            {"traffic_by_opcode.MemData.software", 4, 40, 256, 296},
            {"traffic_by_opcode.MemWrite.software", 1, 10, 64, 74},
            {"traffic_by_opcode.MemAck.software", 1, 10, 0, 10},
            {"traffic_by_link.directory_to_memory", 5, 50, 64, 114},
            {"traffic_by_link.memory_to_directory", 5, 50, 256, 306}}},
        {"software-evict", "software-evict",
         {3, 2, 0, 0, 0, 5, 0, 0, 0, 5, 2, 0, {0, 3, 0, 0}, {0, 2, 0, 0}, 0, 0, 0, 0, 0, 0, 0, 0}, 0, 0, {
            {"traffic_by_opcode.MemRead.software", 5, 50, 0, 50},
            {"traffic_by_opcode.MemData.software", 5, 50, 320, 370},
            {"traffic_by_opcode.MemWrite.software", 2, 20, 128, 148},
            {"traffic_by_opcode.MemAck.software", 2, 20, 0, 20},
            {"traffic_by_link.directory_to_memory", 7, 70, 128, 198},
            {"traffic_by_link.memory_to_directory", 7, 70, 320, 390}}},
    };
    const auto load = [](const char* trace, const char* config_name) {
        std::ifstream config_file(config_path(config_name));
        std::ifstream trace_file(std::string("workloads/tests/") + trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        const auto config = parse_config(config_file);
        return std::make_pair(config, parse_trace(trace_file, config));
    };
    for (const auto& test : cases) {
        const auto [config, records] = load(test.trace, test.config);
        const auto result = replay(config, records);
        const std::string context = std::string(test.trace) + " on " + test.config;
        const auto actual = counter_values(result.counters);
        const auto expected = counter_values(test.expected);
        for (std::size_t i = 0; i < expected.size(); ++i)
            check(actual[i] == expected[i], context + " " + expected[i].first + ": expected " +
                  std::to_string(expected[i].second) + ", got " + std::to_string(actual[i].second));
        std::map<std::string, std::uint64_t> wanted{{"invalidated_lines.software", test.invalidated_software},
                                                    {"dirty_writeback_lines.software", test.flushed}};
        for (const auto& row : test.rows) {
            const std::string path = row.path;
            wanted[path + ".messages"] = row.messages;
            wanted[path + ".control_bytes"] = row.control_bytes;
            wanted[path + ".payload_bytes"] = row.payload_bytes;
            wanted[path + ".logical_bytes"] = row.logical_bytes;
        }
        std::size_t listed = 0;
        for (const auto& [path, value] : v4_counter_values(result.v4_counters)) {
            const auto found = wanted.find(path);
            const auto want = found == wanted.end() ? 0 : found->second;
            listed += found != wanted.end();
            check(value == want, context + " " + path + ": expected " + std::to_string(want) +
                  ", got " + std::to_string(value));
        }
        check(listed == wanted.size(), context + ": a listed row is not a result path");
    }
    // The evictions wrote both dirty lines; the CPU ends with B in way 0, A in way 1.
    const auto [evict_config, evict_records] = load("software-evict", "software-evict");
    const auto evicted = replay(evict_config, evict_records).final_state;
    CHECK(evicted.memory.at(0x1000)[0] == 0x88 && evicted.memory.at(0x1040)[0] == 0x08);
    CHECK(evicted.caches[0].slots[0].line == 0x1040 && evicted.caches[0].slots[1].line == 0x1000);
    CHECK(!evicted.caches[0].slots[0].dirty && !evicted.caches[0].slots[1].dirty);
    // A software result names its mode and the software cause.
    const auto [handoff_config, handoff_records] = load("software-handoff", "software-default");
    std::ostringstream json;
    write_result_json(json, handoff_config, replay(handoff_config, handoff_records));
    CHECK(json.str().find("\"mode\": \"software\"") != std::string::npos);
    CHECK(json.str().find("\"split_replacement\": 0,\n      \"software\": 1\n") != std::string::npos);
    // The rejected handoff and the missing return handoff fail in software mode
    // and complete in line mode, where HANDOFF does nothing.
    for (const auto& [trace, error] : std::vector<std::pair<const char*, const char*>>{
             {"software-handoff-reject", "seq 2 agent 0 address 8192: HANDOFF: consumer 1 holds dirty line 8256"},
             {"software-missing-handoff", "seq 4 read data: byte 0x1000 expected 0x11 actual 0x88"}}) {
        const auto software = load(trace, "software-default"); // Lambdas cannot capture bindings in C++17.
        if (std::string(trace) == "software-handoff-reject")
            rejects<InputError>([&] { replay(software.first, software.second); }, error);
        else
            rejects<ModelError>([&] { replay(software.first, software.second); }, error);
        const auto [line, line_records] = load(trace, "default");
        CHECK(replay(line, line_records).completed_records == line_records.size());
    }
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

// Hand-derived counts from workloads/tests/README.md (Miss causes and
// bypass-eligible lookups), made before running the model. Every model-only
// counter is checked, 0 unless listed; listed shared counters are checked too.
void miss_cause_trace_replay() {
    struct Row {
        const char* path;
        std::uint64_t value;
    };
    using Rows = std::vector<Row>;
    struct Case {
        const char* trace;
        const char* config;
        Rows rows;
        // A field set in code on top of the config file, named in the context.
        const char* variant = "";
        void (*edit)(Config&) = nullptr;
    };
    // Later rows replace earlier ones with the same path.
    const auto plus = [](Rows rows, const Rows& more) {
        rows.insert(rows.end(), more.begin(), more.end());
        return rows;
    };
    const auto sectored = [](Config& config) { config.region_entry = RegionEntryFormat::Sectored; };
    const auto exclusive = [](Config& config) { config.read_grant = ReadGrant::Exclusive; };
    const Rows line_peaks{{"peak_line_entries_live", 1}, {"peak_region_entries_live", 0}};
    const Rows region_peaks{{"peak_line_entries_live", 0}, {"peak_region_entries_live", 1}};
    const Rows coherence_write{
        {"read_ops", 3}, {"write_ops", 1}, {"cache_read_hits", 0}, {"cache_write_hits", 0},
        {"cache_data_misses", 3}, {"cache_permission_misses", 1}, {"directory_demand_lookups", 4},
        {"memory_line_reads", 4}, {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1},
        {"invalidated_lines.coherence", 1}, {"false_invalidated_lines", 0}, {"collateral_downgraded_lines", 0},
        {"split_line_allocations", 0}, {"split_owner_transfers", 0},
        {"data_miss_causes.cold", 2}, {"data_miss_causes.coherence", 1}};
    const auto coherence_write_exclusive =
        plus(coherence_write, {{"downgraded_lines", 2}, {"permission_miss_causes.coherence", 1}});
    const auto coherence_write_shared =
        plus(coherence_write, {{"downgraded_lines", 1}, {"permission_miss_causes.shared_grant", 1}});
    const auto coherence_write_dual =
        plus(coherence_write_exclusive, {{"split_line_allocations", 1}, {"split_owner_transfers", 1},
                                         {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}});
    const Rows region_coherence{
        {"read_ops", 5}, {"write_ops", 2}, {"cache_read_hits", 0}, {"cache_write_hits", 0},
        {"cache_data_misses", 5}, {"cache_permission_misses", 2}, {"directory_demand_lookups", 7},
        {"directory_release_lookups", 0}, {"memory_line_reads", 7}, {"memory_line_writes", 2},
        {"dirty_writeback_lines.coherence", 2}, {"invalidated_lines.coherence", 2}, {"false_invalidated_lines", 1},
        {"peak_region_entries_live", 1}, {"region_directory_evictions", 0},
        {"data_miss_causes.cold", 4}, {"data_miss_causes.coherence", 1},
        {"permission_miss_causes.coherence", 1}, {"bypass_eligible_lookups", 1}};
    const Rows line_sharer{
        {"read_ops", 1}, {"write_ops", 3}, {"cache_read_hits", 0}, {"cache_write_hits", 0},
        {"cache_data_misses", 3}, {"cache_permission_misses", 1}, {"directory_demand_lookups", 4},
        {"memory_line_reads", 4}, {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1},
        {"downgraded_lines", 1}, {"collateral_downgraded_lines", 0}, {"invalidated_lines.coherence", 1},
        {"false_invalidated_lines", 0}, {"split_line_allocations", 1}, {"split_owner_transfers", 0},
        {"line_directory_evictions", 0}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1},
        {"data_miss_causes.cold", 3}};
    const Rows silent_exclusive{
        {"read_ops", 5}, {"write_ops", 1}, {"cache_read_hits", 0}, {"cache_write_hits", 0},
        {"cache_data_misses", 5}, {"cache_permission_misses", 1}, {"directory_demand_lookups", 6},
        {"directory_release_lookups", 0}, {"memory_line_reads", 6}, {"memory_line_writes", 1},
        {"dirty_writeback_lines.coherence", 1},
        {"data_miss_causes.cold", 4}, {"data_miss_causes.cache_replacement", 1}};
    const std::vector<Case> cases{
        {"miss-causes-line", "line-evict", {
            {"cache_data_misses", 8}, {"cache_permission_misses", 2}, {"directory_demand_lookups", 10},
            {"invalidated_lines.coherence", 1}, {"invalidated_lines.cache_replacement", 1},
            {"invalidated_lines.directory_replacement", 3},
            {"data_miss_causes.cold", 4}, {"data_miss_causes.coherence", 1},
            {"data_miss_causes.directory_replacement", 2}, {"data_miss_causes.cache_replacement", 1},
            {"permission_miss_causes.shared_grant", 1}, {"permission_miss_causes.coherence", 1}}},
        {"miss-causes-region", "region-one-entry", {
            {"cache_data_misses", 10}, {"cache_permission_misses", 2}, {"directory_demand_lookups", 12},
            {"downgraded_lines", 8}, {"collateral_downgraded_lines", 7},
            {"invalidated_lines.coherence", 4}, {"false_invalidated_lines", 3},
            {"invalidated_lines.directory_replacement", 4}, {"region_directory_evictions", 2},
            {"data_miss_causes.cold", 6}, {"data_miss_causes.false_invalidation", 1},
            {"data_miss_causes.coherence", 1}, {"data_miss_causes.directory_replacement", 2},
            {"permission_miss_causes.collateral_downgrade", 1}, {"permission_miss_causes.shared_grant", 1},
            {"bypass_eligible_lookups", 4}}},
        {"miss-causes-dual", "dual-small-l", {
            {"cache_data_misses", 10}, {"cache_permission_misses", 2}, {"directory_demand_lookups", 12},
            {"invalidated_lines.coherence", 2}, {"invalidated_lines.split_replacement", 5},
            {"split_line_allocations", 4}, {"split_owner_transfers", 3}, {"line_directory_evictions", 3},
            {"data_miss_causes.cold", 5}, {"data_miss_causes.coherence", 2},
            {"data_miss_causes.split_replacement", 3},
            {"permission_miss_causes.coherence", 1}, {"permission_miss_causes.shared_grant", 1},
            {"owner_region_lookups", 3}}},
        {"miss-causes-exclusive", "line-exclusive", {
            {"write_ops", 2}, {"cache_write_hits", 1}, {"cache_data_misses", 4}, {"cache_permission_misses", 1},
            {"directory_demand_lookups", 5}, {"downgraded_lines", 1}, {"invalidated_lines.coherence", 1},
            {"data_miss_causes.cold", 4}, {"permission_miss_causes.sharer_present", 1}}},
        {"miss-causes-exclusive", "region-exclusive", {
            {"write_ops", 2}, {"cache_write_hits", 0}, {"cache_data_misses", 4}, {"cache_permission_misses", 2},
            {"directory_demand_lookups", 6}, {"downgraded_lines", 2}, {"collateral_downgraded_lines", 1},
            {"invalidated_lines.coherence", 2}, {"false_invalidated_lines", 1},
            {"data_miss_causes.cold", 4}, {"permission_miss_causes.sharer_present", 1},
            {"permission_miss_causes.region_sharer", 1}, {"bypass_eligible_lookups", 1}}},
        {"miss-causes-exclusive", "dual-exclusive", {
            {"write_ops", 2}, {"cache_write_hits", 1}, {"cache_data_misses", 4}, {"cache_permission_misses", 1},
            {"directory_demand_lookups", 5}, {"downgraded_lines", 1}, {"invalidated_lines.coherence", 1},
            {"split_line_allocations", 1}, {"split_owner_transfers", 1},
            {"data_miss_causes.cold", 4}, {"permission_miss_causes.sharer_present", 1},
            {"owner_region_lookups", 1}}},
        {"miss-causes-region-exclusive", "region-evict-exclusive", {
            {"read_ops", 6}, {"write_ops", 1}, {"cache_data_misses", 6}, {"cache_permission_misses", 1},
            {"directory_demand_lookups", 7}, {"directory_release_lookups", 2},
            {"downgraded_lines", 1}, {"collateral_downgraded_lines", 1}, {"invalidated_lines.coherence", 1},
            {"invalidated_lines.cache_replacement", 2}, {"false_invalidated_lines", 1},
            {"data_miss_causes.cold", 6}, {"permission_miss_causes.shared_grant", 1},
            {"bypass_eligible_lookups", 2}}},
        {"miss-causes-exclusive-coherence", "line-exclusive", plus(coherence_write_exclusive, line_peaks)},
        {"miss-causes-exclusive-coherence", "default", plus(coherence_write_shared, line_peaks)},
        {"miss-causes-exclusive-coherence", "region-exclusive", plus(coherence_write_exclusive, region_peaks)},
        {"miss-causes-exclusive-coherence", "region-default", plus(coherence_write_shared, region_peaks)},
        {"miss-causes-exclusive-coherence", "region-exclusive", plus(coherence_write_exclusive, region_peaks),
         ", sectored", sectored},
        {"miss-causes-exclusive-coherence", "region-default", plus(coherence_write_shared, region_peaks),
         ", sectored", sectored},
        {"miss-causes-exclusive-coherence", "dual-exclusive", coherence_write_dual},
        {"miss-causes-exclusive-coherence", "dual-default", coherence_write_dual},
        {"miss-causes-region-coherence", "region-exclusive", plus(region_coherence, {
            {"downgraded_lines", 6}, {"collateral_downgraded_lines", 4},
            {"permission_miss_causes.collateral_downgrade", 1}})},
        {"miss-causes-region-coherence", "region-default", plus(region_coherence, {
            {"downgraded_lines", 4}, {"collateral_downgraded_lines", 2},
            {"permission_miss_causes.shared_grant", 1}})},
        {"miss-causes-dual-line-sharer", "dual-exclusive",
         plus(line_sharer, {{"permission_miss_causes.sharer_present", 1}})},
        {"miss-causes-dual-line-sharer", "dual-default",
         plus(line_sharer, {{"permission_miss_causes.shared_grant", 1}})},
        {"miss-causes-silent-exclusive", "region-silent", plus(silent_exclusive, {
            {"downgraded_lines", 3}, {"collateral_downgraded_lines", 2}, {"invalidated_lines.coherence", 2},
            {"false_invalidated_lines", 2}, {"invalidated_lines.cache_replacement", 1}, {"silent_evictions", 1},
            {"empty_probe_targets", 0}, {"peak_line_entries_live", 0}, {"peak_region_entries_live", 1},
            {"permission_miss_causes.region_sharer", 1}, {"bypass_eligible_lookups", 2}}),
         ", read_grant exclusive", exclusive},
        {"miss-causes-silent-exclusive", "line-silent", plus(silent_exclusive, {
            {"downgraded_lines", 1}, {"collateral_downgraded_lines", 0}, {"invalidated_lines.coherence", 0},
            {"false_invalidated_lines", 0}, {"invalidated_lines.cache_replacement", 2}, {"silent_evictions", 2},
            {"empty_probe_targets", 2}, {"peak_line_entries_live", 3}, {"peak_region_entries_live", 0},
            {"permission_miss_causes.sharer_present", 1}}),
         ", read_grant exclusive", exclusive},
        {"producer-consumer", "default", {
            {"data_miss_causes.cold", 2}, {"data_miss_causes.coherence", 1},
            {"permission_miss_causes.shared_grant", 1}}},
        {"producer-consumer", "region-default", {
            {"data_miss_causes.cold", 2}, {"data_miss_causes.coherence", 1},
            {"permission_miss_causes.shared_grant", 1}}},
        {"producer-consumer", "dual-default", {
            {"data_miss_causes.cold", 2}, {"data_miss_causes.coherence", 1},
            {"permission_miss_causes.shared_grant", 1}}},
        {"producer-consumer", "software-default", {
            {"data_miss_causes.cold", 2}, {"data_miss_causes.software", 1}}},
        {"software-evict", "software-evict", {
            {"data_miss_causes.cold", 3}, {"data_miss_causes.cache_replacement", 2}}},
        {"dual-region-evict", "dual-small-e", {
            {"data_miss_causes.cold", 5}, {"data_miss_causes.directory_replacement", 1},
            {"owner_region_lookups", 2}}},
        {"upgrade", "line-permission", {
            {"data_miss_causes.cold", 3}, {"data_miss_causes.coherence", 1},
            {"permission_miss_causes.shared_grant", 2}}},
        {"upgrade", "region-permission", {
            {"data_miss_causes.cold", 3}, {"data_miss_causes.coherence", 1},
            {"permission_miss_causes.shared_grant", 1}, {"bypass_eligible_lookups", 1}}},
        {"upgrade", "dual-permission", {
            {"data_miss_causes.cold", 3}, {"data_miss_causes.coherence", 1},
            {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 1}}},
        {"silent-then-write", "line-silent-perm", {
            {"data_miss_causes.cold", 4}, {"data_miss_causes.cache_replacement", 1}}},
        {"silent-then-write", "region-silent-perm", {
            {"data_miss_causes.cold", 4}, {"data_miss_causes.cache_replacement", 1}}},
        {"silent-then-write", "dual-silent-perm", {
            {"data_miss_causes.cold", 4}, {"data_miss_causes.cache_replacement", 1},
            {"bypass_eligible_lookups", 1}, {"owner_region_lookups", 1}}},
    };
    for (const auto& test : cases) {
        std::ifstream config_file(config_path(test.config));
        std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
        CHECK(config_file.is_open() && trace_file.is_open());
        auto config = parse_config(config_file);
        if (test.edit) test.edit(config);
        const auto result = replay(config, parse_trace(trace_file, config));
        const std::string context = std::string(test.trace) + " on " + test.config + test.variant;
        std::map<std::string, std::uint64_t> expected;
        for (const auto& row : test.rows) expected[row.path] = row.value;
        std::size_t listed = 0;
        const auto compare = [&](const std::string& path, std::uint64_t value, bool unlisted_zero) {
            const auto found = expected.find(path);
            if (found == expected.end() && !unlisted_zero) return;
            const auto want = found == expected.end() ? 0 : found->second;
            listed += found != expected.end();
            check(value == want, context + " " + path + ": expected " + std::to_string(want) + ", got " +
                  std::to_string(value));
        };
        CHECK(result.model_only_counters.has_value());
        for (const auto& [path, value] : model_only_counter_values(*result.model_only_counters))
            compare(path, value, true);
        for (const auto& [path, value] : counter_values(result.counters)) compare(path, value, false);
        for (const auto& [path, value] : v4_counter_values(result.v4_counters))
            if (path.compare(0, 8, "traffic_") != 0) compare(path, value, false);
        check(listed == expected.size(), context + ": a listed row is not a result path");
    }
}

// The files in directory whose names end in suffix, sorted.
std::vector<std::string> files(const std::string& directory, const std::string& suffix) {
    std::vector<std::string> found;
    DIR* dir = opendir(directory.c_str());
    check(dir != nullptr, "cannot list " + directory);
    while (const dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
            found.push_back(directory + "/" + name);
    }
    closedir(dir);
    std::sort(found.begin(), found.end());
    return found;
}

// Every counter of a replay but the traffic entries, by flat result-JSON path.
std::map<std::string, std::uint64_t> scalar_counters(const ReplayResult& result) {
    std::map<std::string, std::uint64_t> values;
    for (const auto& item : counter_values(result.counters)) values.insert(item);
    for (const auto& item : v4_counter_values(result.v4_counters))
        if (item.first.compare(0, 8, "traffic_") != 0) values.insert(item);
    for (const auto& item : model_only_counter_values(*result.model_only_counters)) values.insert(item);
    return values;
}

// A dual config file with the owner bypass on; the hand traces use 4 tags in one set.
Config bypass_config(const std::string& name, std::uint64_t entries = 4, std::uint64_t ways = 4) {
    std::ifstream file(config_path(name));
    check(file.is_open(), "cannot open " + config_path(name));
    auto config = parse_config(file);
    config.owner_bypass_entries = entries;
    config.owner_bypass_ways = ways;
    return config;
}

// A hand-counted run of workloads/tests/<trace>-v1.trace. Every counter outside
// traffic is 0 unless listed. Messages are per opcode over all causes, or
// "Opcode.cause"; "total.cause" sums one cause over every opcode. Links are
// messages, control, payload and logical bytes. Empty messages or links are
// not checked; otherwise unlisted ones are 0.
using Links = std::map<std::string, std::array<std::uint64_t, 4>>;
struct HandCount {
    const char* trace;
    std::string label;
    Config config;
    std::map<std::string, std::uint64_t> counters;
    std::map<std::string, std::uint64_t> messages;
    Links links;
};

// Replays one hand count (invariants and scoreboard after every record) and
// appends each mismatch to mismatches, so a case's mismatches are reported together.
void compare_hand_count(const HandCount& test, std::string& mismatches) {
    const auto context = std::string(test.trace) + " on " + test.label + ": ";
    std::ifstream trace_file(std::string("workloads/tests/") + test.trace + "-v1.trace");
    check(trace_file.is_open(), context + "cannot open the trace");
    const auto records = parse_trace(trace_file, test.config);
    const auto result = replay(test.config, records);
    check_traffic_totals(test.config, result, context);
    const auto compare = [&](const std::string& name, std::uint64_t expected, std::uint64_t actual) {
        ++checks;
        if (expected != actual)
            mismatches += context + name + ": hand " + std::to_string(expected) + ", model " +
                          std::to_string(actual) + "\n";
    };
    const auto counters = scalar_counters(result);
    for (const auto& item : counters) {
        const auto found = test.counters.find(item.first);
        compare(item.first, found == test.counters.end() ? 0 : found->second, item.second);
    }
    for (const auto& item : test.counters)
        check(counters.count(item.first) == 1, context + "unknown counter " + item.first);
    const auto& v = result.v4_counters;
    if (!test.messages.empty()) {
        for (std::size_t op = 0; op < opcode_count; ++op) {
            const auto found = test.messages.find(opcode_names[op]);
            compare(std::string("messages ") + opcode_names[op], found == test.messages.end() ? 0 : found->second,
                    messages(v, static_cast<Opcode>(op)));
        }
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause) {
            std::uint64_t total = 0;
            for (std::size_t op = 0; op < opcode_count; ++op) {
                const auto n = v.traffic_by_opcode[op][cause].messages;
                total += n;
                const auto found = test.messages.find(std::string(opcode_names[op]) + "." + traffic_cause_names[cause]);
                if (found != test.messages.end()) compare(found->first, found->second, n);
            }
            const auto found = test.messages.find(std::string("total.") + traffic_cause_names[cause]);
            if (found != test.messages.end()) compare(found->first, found->second, total);
        }
    }
    if (!test.links.empty()) {
        for (std::size_t link = 0; link < link_count; ++link) {
            const auto& t = v.traffic_by_link[link];
            const auto found = test.links.find(link_names[link]);
            const auto want = found == test.links.end() ? std::array<std::uint64_t, 4>{} : found->second;
            const std::array<std::uint64_t, 4> got{t.messages, t.control_bytes, t.payload_bytes, t.logical_bytes};
            for (std::size_t i = 0; i < 4; ++i)
                compare(std::string("link ") + link_names[link] + " [" + std::to_string(i) + "]", want[i], got[i]);
        }
    }
}

// Hand-derived counts from workloads/tests/README.md (Owner bypass), made from
// the specification before running the model.
void bypass_trace_replay() {
    using Case = HandCount;
    auto small_caches = bypass_config("dual-default");
    small_caches.cpu_cache_lines = small_caches.accel_cache_lines = small_caches.cache_ways = 2;
    auto sweep16 = bypass_config("dual-small-e");
    sweep16.region_lines = 16;
    auto tag_round_robin = bypass_config("dual-default", 2, 2);
    tag_round_robin.directory_region_entries = tag_round_robin.directory_region_ways = 8;
    tag_round_robin.cpu_cache_lines = 16;
    tag_round_robin.accel_cache_lines = tag_round_robin.cache_ways = 4;
    auto tag_tree_plru = tag_round_robin;
    tag_tree_plru.replacement = Replacement::TreePlru;
    auto revoked_regrant = bypass_config("dual-default");
    revoked_regrant.cpu_cache_lines = 8;
    revoked_regrant.accel_cache_lines = revoked_regrant.cache_ways = 2;
    auto line_release = bypass_config("dual-default");
    line_release.cpu_cache_lines = line_release.cache_ways = 2;
    line_release.accel_cache_lines = 8;
    const std::map<std::string, std::uint64_t> tag_counters{
        {"read_ops", 14}, {"write_ops", 3}, {"cache_read_hits", 3}, {"cache_data_misses", 14},
        {"memory_line_reads", 14}, {"invalidated_lines.cache_replacement", 1}, {"directory_release_lookups", 1},
        {"data_miss_causes.cold", 14}, {"peak_region_entries_live", 6}};
    auto tag_round_robin_counters = tag_counters, tag_tree_plru_counters = tag_counters;
    tag_round_robin_counters.insert({{"directory_demand_lookups", 9}, {"owner_region_lookups", 3},
                                     {"bypass.bypassed_misses", 5}, {"bypass.bypass_grants", 9},
                                     {"bypass.bypass_table_evictions", 5}});
    tag_tree_plru_counters.insert({{"directory_demand_lookups", 8}, {"owner_region_lookups", 2},
                                   {"bypass.bypassed_misses", 6}, {"bypass.bypass_grants", 8},
                                   {"bypass.bypass_table_evictions", 4}});
    const std::map<std::string, std::uint64_t> sweep_counters{
        {"read_ops", 8}, {"write_ops", 4}, {"cache_data_misses", 12}, {"directory_demand_lookups", 8},
        {"memory_line_reads", 12}, {"memory_line_writes", 4}, {"downgraded_lines", 2},
        {"dirty_writeback_lines.coherence", 1}, {"invalidated_lines.directory_replacement", 7},
        {"dirty_writeback_lines.directory_replacement", 3}, {"region_directory_evictions", 5},
        {"split_line_allocations", 2}, {"split_owner_transfers", 1}, {"empty_probe_targets", 1},
        {"data_miss_causes.cold", 9}, {"data_miss_causes.directory_replacement", 3},
        {"peak_line_entries_live", 2}, {"peak_region_entries_live", 1}, {"bypass.bypassed_misses", 4},
        {"bypass.bypass_grants", 5}, {"bypass.bypass_grants_refused", 1}, {"bypass.bypass_revocations.split", 2},
        {"bypass.bypass_revocations.region_replacement", 3}, {"bypass.bypass_stale_probes", 1},
        {"bypass.bypass_sweep_probes", 5}};
    const std::map<std::string, std::uint64_t> sweep_messages{
        {"GetS", 7}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 6}, {"ProbeS", 2}, {"ProbeI", 5}, {"ProbeData", 4},
        {"ProbeDone", 7}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 12}, {"MemWrite", 4}, {"MemData", 12},
        {"MemAck", 4}, {"ProbeI.directory_replacement", 5}, {"ProbeData.directory_replacement", 3},
        {"ProbeDone.directory_replacement", 5}, {"MemWrite.directory_replacement", 3},
        {"MemAck.directory_replacement", 3}, {"total.coherence", 63}, {"total.directory_replacement", 19}};
    const Links sweep_links{{"cache_to_directory", {27, 270, 256, 526}}, {"directory_to_cache", {23, 230, 512, 742}},
                            {"directory_to_memory", {16, 160, 256, 416}}, {"memory_to_directory", {16, 160, 768, 928}}};
    auto sweep16_links = sweep_links;
    sweep16_links["directory_to_cache"] = {23, 240, 512, 752};
    const std::map<std::string, std::uint64_t> split_write{
        {"read_ops", 3}, {"write_ops", 3}, {"cache_read_hits", 2}, {"cache_data_misses", 3},
        {"cache_permission_misses", 1}, {"directory_demand_lookups", 4}, {"memory_line_reads", 4},
        {"split_line_allocations", 2}, {"empty_probe_targets", 3}, {"data_miss_causes.cold", 3},
        {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 3},
        {"peak_line_entries_live", 2}, {"peak_region_entries_live", 1}};
    auto split_write_shared = split_write, split_write_exclusive = split_write;
    split_write_shared["permission_miss_causes.shared_grant"] = 1;
    split_write_exclusive["permission_miss_causes.sharer_present"] = 1;
    const std::map<std::string, std::uint64_t> split_write_messages{
        {"GetS", 1}, {"GetM", 3}, {"GrantS", 1}, {"GrantM", 3}, {"ProbeS", 1}, {"ProbeI", 2}, {"ProbeDone", 3},
        {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 4}, {"MemData", 4}};
    const Links split_write_links{{"cache_to_directory", {11, 110, 0, 110}}, {"directory_to_cache", {11, 110, 256, 366}},
                                  {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}};
    const std::vector<Case> cases{
        {"owner-bypass-grant", "dual-default", bypass_config("dual-default"),
         {{"read_ops", 4}, {"write_ops", 2}, {"cache_read_hits", 2}, {"cache_data_misses", 4},
          {"directory_demand_lookups", 1}, {"memory_line_reads", 4}, {"data_miss_causes.cold", 4},
          {"peak_region_entries_live", 1}, {"bypass.bypassed_misses", 3}, {"bypass.bypass_grants", 1}},
         {{"GetS", 1}, {"GrantM", 1}, {"Commit", 1}, {"CommitAck", 1}, {"MemRead", 4}, {"MemData", 4}},
         {{"cache_to_directory", {2, 20, 0, 20}}, {"directory_to_cache", {2, 20, 64, 84}},
          {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}}},
        {"owner-bypass-split-read", "dual-default", bypass_config("dual-default"),
         {{"read_ops", 3}, {"write_ops", 2}, {"cache_read_hits", 2}, {"cache_data_misses", 3},
          {"directory_demand_lookups", 2}, {"memory_line_reads", 3}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"split_line_allocations", 1},
          {"data_miss_causes.cold", 3}, {"bypass.bypassed_misses", 1}, {"bypass.bypass_grants", 1},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 1},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}},
         {{"GetS", 1}, {"GetM", 1}, {"GrantS", 1}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 1}, {"ProbeDone", 1},
          {"Commit", 2}, {"CommitAck", 2}, {"MemRead", 3}, {"MemWrite", 1}, {"MemData", 3}, {"MemAck", 1}},
         {{"cache_to_directory", {6, 60, 64, 124}}, {"directory_to_cache", {5, 50, 128, 178}},
          {"directory_to_memory", {4, 40, 64, 104}}, {"memory_to_directory", {4, 40, 192, 232}}}},
        {"owner-bypass-split-read", "dual-forward", bypass_config("dual-forward"),
         {{"read_ops", 3}, {"write_ops", 2}, {"cache_read_hits", 2}, {"cache_data_misses", 3},
          {"directory_demand_lookups", 2}, {"memory_line_reads", 2}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"forwarded_lines", 1},
          {"split_line_allocations", 1}, {"data_miss_causes.cold", 3}, {"bypass.bypassed_misses", 1},
          {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 1},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}},
         {{"GetS", 1}, {"GetM", 1}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 1}, {"ProbeDone", 1},
          {"FwdData", 1}, {"Commit", 2}, {"CommitAck", 2}, {"MemRead", 2}, {"MemWrite", 1}, {"MemData", 2},
          {"MemAck", 1}},
         {{"cache_to_directory", {6, 60, 64, 124}}, {"directory_to_cache", {4, 40, 64, 104}},
          {"cache_to_cache", {1, 10, 64, 74}}, {"directory_to_memory", {3, 30, 64, 94}},
          {"memory_to_directory", {3, 30, 128, 158}}}},
        {"owner-bypass-split-write", "dual-default", bypass_config("dual-default"), split_write_shared,
         split_write_messages, split_write_links},
        {"owner-bypass-split-write", "dual-exclusive", bypass_config("dual-exclusive"), split_write_exclusive,
         split_write_messages, split_write_links},
        {"owner-bypass-revoked-miss", "dual-default", bypass_config("dual-default"),
         {{"read_ops", 4}, {"write_ops", 2}, {"cache_read_hits", 1}, {"cache_data_misses", 5},
          {"directory_demand_lookups", 5}, {"memory_line_reads", 5}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"split_line_allocations", 2},
          {"split_owner_transfers", 1}, {"empty_probe_targets", 1}, {"owner_region_lookups", 2},
          {"data_miss_causes.cold", 5}, {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_stale_probes", 1}, {"peak_line_entries_live", 2}, {"peak_region_entries_live", 1}},
         {{"GetS", 3}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 3}, {"ProbeS", 2}, {"ProbeData", 1}, {"ProbeDone", 2},
          {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemWrite", 1}, {"MemData", 5}, {"MemAck", 1}},
         {{"cache_to_directory", {13, 130, 64, 194}}, {"directory_to_cache", {12, 120, 320, 440}},
          {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}},
        {"owner-bypass-releases", "dual-default, 2-line caches", small_caches,
         {{"read_ops", 10}, {"write_ops", 4}, {"cache_data_misses", 14}, {"directory_demand_lookups", 11},
          {"directory_release_lookups", 9}, {"memory_line_reads", 14}, {"memory_line_writes", 4},
          {"invalidated_lines.cache_replacement", 9}, {"invalidated_lines.coherence", 2},
          {"dirty_writeback_lines.cache_replacement", 4}, {"split_line_allocations", 4},
          {"split_owner_transfers", 1}, {"empty_probe_targets", 2}, {"owner_region_lookups", 1},
          {"data_miss_causes.cold", 13}, {"data_miss_causes.coherence", 1}, {"peak_line_entries_live", 2},
          {"peak_region_entries_live", 3}, {"bypass.bypassed_misses", 3}, {"bypass.bypass_grants", 6},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 3},
          {"bypass.bypass_unseen_releases", 2}},
         {{"GetS", 8}, {"GetM", 3}, {"PutS", 5}, {"PutM", 4}, {"GrantS", 2}, {"GrantM", 9}, {"ReleaseAck", 9},
          {"ProbeS", 2}, {"ProbeI", 2}, {"ProbeDone", 4}, {"Commit", 11}, {"CommitAck", 11}, {"MemRead", 14},
          {"MemWrite", 4}, {"MemData", 14}, {"MemAck", 4}, {"total.coherence", 80}, {"total.cache_replacement", 26}},
         {{"cache_to_directory", {35, 350, 256, 606}}, {"directory_to_cache", {35, 350, 704, 1054}},
          {"directory_to_memory", {18, 180, 256, 436}}, {"memory_to_directory", {18, 180, 896, 1076}}}},
        {"owner-bypass-sweep", "dual-small-e", bypass_config("dual-small-e"), sweep_counters, sweep_messages,
         sweep_links},
        {"owner-bypass-sweep", "dual-small-e, R = 16", sweep16, sweep_counters, sweep_messages, sweep16_links},
        {"owner-bypass-grant-refused", "dual-small-e", bypass_config("dual-small-e"),
         {{"read_ops", 4}, {"write_ops", 2}, {"cache_data_misses", 6}, {"directory_demand_lookups", 6},
          {"memory_line_reads", 6}, {"memory_line_writes", 2}, {"downgraded_lines", 1},
          {"dirty_writeback_lines.coherence", 1}, {"invalidated_lines.directory_replacement", 2},
          {"dirty_writeback_lines.directory_replacement", 1}, {"region_directory_evictions", 2},
          {"split_line_allocations", 1}, {"empty_probe_targets", 1}, {"owner_region_lookups", 1},
          {"data_miss_causes.cold", 5}, {"data_miss_causes.directory_replacement", 1},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"bypass.bypass_grants", 2},
          {"bypass.bypass_grants_refused", 1}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_revocations.region_replacement", 1}, {"bypass.bypass_stale_probes", 1},
          {"bypass.bypass_sweep_probes", 2}},
         {{"GetS", 4}, {"GetM", 2}, {"GrantS", 1}, {"GrantM", 5}, {"ProbeS", 1}, {"ProbeI", 3}, {"ProbeData", 2},
          {"ProbeDone", 4}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemWrite", 2}, {"MemData", 6},
          {"MemAck", 2}, {"total.coherence", 43}, {"total.directory_replacement", 7}},
         {{"cache_to_directory", {18, 180, 128, 308}}, {"directory_to_cache", {16, 160, 384, 544}},
          {"directory_to_memory", {8, 80, 128, 208}}, {"memory_to_directory", {8, 80, 384, 464}}}},
        {"owner-bypass-table-capacity", "dual-default, 1 tag", bypass_config("dual-default", 1, 1),
         {{"read_ops", 2}, {"write_ops", 6}, {"cache_read_hits", 1}, {"cache_data_misses", 7},
          {"directory_demand_lookups", 5}, {"memory_line_reads", 7}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"split_line_allocations", 1},
          {"owner_region_lookups", 2}, {"data_miss_causes.cold", 7}, {"peak_line_entries_live", 1},
          {"peak_region_entries_live", 2}, {"bypass.bypassed_misses", 2}, {"bypass.bypass_grants", 4},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 1},
          {"bypass.bypass_table_evictions", 3}},
         {{"GetS", 1}, {"GetM", 4}, {"GrantS", 1}, {"GrantM", 4}, {"ProbeS", 1}, {"ProbeData", 1}, {"ProbeDone", 1},
          {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 7}, {"MemWrite", 1}, {"MemData", 7}, {"MemAck", 1}},
         {{"cache_to_directory", {12, 120, 64, 184}}, {"directory_to_cache", {11, 110, 320, 430}},
          {"directory_to_memory", {8, 80, 64, 144}}, {"memory_to_directory", {8, 80, 448, 528}}}},
        {"owner-bypass-upgrade", "dual-permission", bypass_config("dual-permission"),
         {{"read_ops", 3}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 4},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 4}, {"memory_line_reads", 4},
          {"memory_line_writes", 2}, {"downgraded_lines", 2}, {"dirty_writeback_lines.coherence", 2},
          {"invalidated_lines.coherence", 1}, {"permission_only_grants", 1}, {"split_line_allocations", 1},
          {"data_miss_causes.cold", 3}, {"data_miss_causes.coherence", 1}, {"permission_miss_causes.coherence", 1},
          {"bypass.bypassed_misses", 1}, {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_stale_probes", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}},
         {{"GetS", 2}, {"GetM", 1}, {"Upgrade", 1}, {"GrantS", 2}, {"GrantM", 2}, {"ProbeS", 2}, {"ProbeI", 1},
          {"ProbeData", 2}, {"ProbeDone", 3}, {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 4}, {"MemWrite", 2},
          {"MemData", 4}, {"MemAck", 2}},
         {{"cache_to_directory", {13, 130, 128, 258}}, {"directory_to_cache", {11, 110, 192, 302}},
          {"directory_to_memory", {6, 60, 128, 188}}, {"memory_to_directory", {6, 60, 256, 316}}}},
        {"owner-bypass-silent", "dual-silent", bypass_config("dual-silent"),
         {{"read_ops", 6}, {"cache_data_misses", 6}, {"directory_demand_lookups", 3}, {"memory_line_reads", 6},
          {"silent_evictions", 2}, {"invalidated_lines.cache_replacement", 2}, {"split_line_allocations", 2},
          {"split_owner_transfers", 1}, {"empty_probe_targets", 2}, {"data_miss_causes.cold", 6},
          {"bypass.bypassed_misses", 3}, {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_stale_probes", 1}, {"peak_line_entries_live", 2}, {"peak_region_entries_live", 1}},
         {{"GetS", 3}, {"GrantM", 1}, {"GrantS", 2}, {"ProbeS", 2}, {"ProbeDone", 2}, {"Commit", 3},
          {"CommitAck", 3}, {"MemRead", 6}, {"MemData", 6}},
         {{"cache_to_directory", {8, 80, 0, 80}}, {"directory_to_cache", {8, 80, 192, 272}},
          {"directory_to_memory", {6, 60, 0, 60}}, {"memory_to_directory", {6, 60, 384, 444}}}},
        {"owner-bypass-tag-replacement", "round_robin", tag_round_robin, tag_round_robin_counters,
         {{"GetS", 8}, {"GetM", 1}, {"PutS", 1}, {"GrantM", 9}, {"ReleaseAck", 1}, {"Commit", 9}, {"CommitAck", 9},
          {"MemRead", 14}, {"MemData", 14}, {"total.coherence", 64}, {"total.cache_replacement", 2}},
         {{"cache_to_directory", {19, 190, 0, 190}}, {"directory_to_cache", {19, 190, 576, 766}},
          {"directory_to_memory", {14, 140, 0, 140}}, {"memory_to_directory", {14, 140, 896, 1036}}}},
        {"owner-bypass-tag-replacement", "tree_plru", tag_tree_plru, tag_tree_plru_counters,
         {{"GetS", 7}, {"GetM", 1}, {"PutS", 1}, {"GrantM", 8}, {"ReleaseAck", 1}, {"Commit", 8}, {"CommitAck", 8},
          {"MemRead", 14}, {"MemData", 14}, {"total.coherence", 60}, {"total.cache_replacement", 2}},
         {{"cache_to_directory", {17, 170, 0, 170}}, {"directory_to_cache", {17, 170, 512, 682}},
          {"directory_to_memory", {14, 140, 0, 140}}, {"memory_to_directory", {14, 140, 896, 1036}}}},
        {"owner-bypass-revoked-regrant", "dual-default, 8-line CPU and 2-line accel caches", revoked_regrant,
         {{"read_ops", 6}, {"write_ops", 2}, {"cache_read_hits", 1}, {"cache_data_misses", 7},
          {"directory_demand_lookups", 6}, {"memory_line_reads", 7}, {"memory_line_writes", 1},
          {"invalidated_lines.cache_replacement", 1}, {"dirty_writeback_lines.cache_replacement", 1},
          {"directory_release_lookups", 1}, {"split_line_allocations", 1}, {"empty_probe_targets", 1},
          {"owner_region_lookups", 3}, {"data_miss_causes.cold", 7}, {"peak_line_entries_live", 1},
          {"peak_region_entries_live", 2}, {"bypass.bypassed_misses", 1}, {"bypass.bypass_grants", 2},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 1}},
         {{"GetS", 4}, {"GetM", 2}, {"PutM", 1}, {"GrantM", 6}, {"ProbeI", 1}, {"ProbeDone", 1}, {"Commit", 6},
          {"CommitAck", 6}, {"ReleaseAck", 1}, {"MemRead", 7}, {"MemData", 7}, {"MemWrite", 1}, {"MemAck", 1},
          {"total.coherence", 40}, {"total.cache_replacement", 4}},
         {{"cache_to_directory", {14, 140, 64, 204}}, {"directory_to_cache", {14, 140, 384, 524}},
          {"directory_to_memory", {8, 80, 64, 144}}, {"memory_to_directory", {8, 80, 448, 528}}}},
        {"owner-bypass-line-release", "dual-default, 2-line CPU cache", line_release,
         {{"read_ops", 4}, {"write_ops", 2}, {"cache_data_misses", 6}, {"directory_demand_lookups", 4},
          {"directory_release_lookups", 2}, {"memory_line_reads", 6}, {"memory_line_writes", 2},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1},
          {"dirty_writeback_lines.cache_replacement", 1}, {"invalidated_lines.cache_replacement", 2},
          {"split_line_allocations", 2}, {"empty_probe_targets", 1}, {"data_miss_causes.cold", 6},
          {"peak_line_entries_live", 2}, {"peak_region_entries_live", 2}, {"bypass.bypassed_misses", 2},
          {"bypass.bypass_grants", 2}, {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 2}},
         {{"GetS", 3}, {"GetM", 1}, {"PutM", 1}, {"PutS", 1}, {"GrantS", 2}, {"GrantM", 2}, {"ReleaseAck", 2},
          {"ProbeS", 2}, {"ProbeData", 1}, {"ProbeDone", 2}, {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 6},
          {"MemWrite", 2}, {"MemData", 6}, {"MemAck", 2}, {"total.coherence", 35}, {"total.cache_replacement", 6}},
         {{"cache_to_directory", {13, 130, 128, 258}}, {"directory_to_cache", {12, 120, 256, 376}},
          {"directory_to_memory", {8, 80, 128, 208}}, {"memory_to_directory", {8, 80, 384, 464}}}},
        {"owner-bypass-stale-probe", "dual-default", bypass_config("dual-default"),
         {{"read_ops", 1}, {"write_ops", 2}, {"cache_data_misses", 2}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 3}, {"memory_line_reads", 3}, {"split_line_allocations", 1},
          {"empty_probe_targets", 2}, {"data_miss_causes.cold", 2}, {"permission_miss_causes.shared_grant", 1},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"bypass.bypass_grants", 1},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 2}},
         {{"GetS", 1}, {"GetM", 2}, {"GrantS", 1}, {"GrantM", 2}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeDone", 2},
          {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 3}, {"MemData", 3}, {"total.coherence", 22}},
         {{"cache_to_directory", {8, 80, 0, 80}}, {"directory_to_cache", {8, 80, 192, 272}},
          {"directory_to_memory", {3, 30, 0, 30}}, {"memory_to_directory", {3, 30, 192, 222}}}},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);
    // The README's note on table-capacity with four tags per agent.
    std::ifstream trace_file("workloads/tests/owner-bypass-table-capacity-v1.trace");
    const auto config = bypass_config("dual-default");
    const auto result = replay(config, parse_trace(trace_file, config));
    CHECK(result.counters.directory_demand_lookups == 3 && result.model_only_counters->bypass.bypassed_misses == 4 &&
          result.model_only_counters->bypass.bypass_table_evictions == 0);
}

// Owner bypass properties: every test trace and the generated random traces
// (DGC_REPLAY_TEST_TRACES, from make model-test) on every dual config with
// small bypass tables. Each record is applied with the bypass off and on: the
// read bytes must agree, and the bypass run passes the invariants and the full
// scoreboard check after every record. Lookups plus bypassed misses equal the
// misses. Under notify registration is exact but for the bypass, so every
// empty non-sweep probe counts in bypass_stale_probes. Summed over the generated traces alone (the directed bypass traces
// would satisfy it by themselves), every bypass counter must be nonzero, and
// under notify some GetS must find an S line entry whose mask already names its
// requester: only a split's owner that holds nothing can be in that row.
void bypass_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    const std::vector<std::pair<std::uint64_t, std::uint64_t>> tables{{1, 1}, {2, 2}, {4, 2}};
    BypassCounters total;
    std::uint64_t sharer_rereads = 0, passed = 0, skipped = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : files("configs/dual", ".yml"))
            for (const auto& table : tables) {
                std::ifstream config_file(config_path), trace_file(trace_path);
                const auto off = parse_config(config_file);
                auto on = off;
                on.owner_bypass_entries = table.first;
                on.owner_bypass_ways = table.second;
                const auto context = trace_path + " on " + config_path + " with " + std::to_string(table.first) +
                                     " tags in " + std::to_string(table.second) + " ways";
                std::vector<TraceRecord> records;
                try {
                    records = parse_trace(trace_file, off);
                    replay(off, records);
                } catch (const std::exception&) {
                    ++skipped; // Too many agents for the config, or a negative test.
                    continue;
                }
                CoherenceModel off_model(off), on_model(on);
                ByteScoreboard board(on);
                Metrics metrics(on);
                std::uint64_t empty_line_probes = 0; // Empty ProbeDones of non-sweep probes.
                bool sweep_probe = false;
                for (const auto& record : records) {
                    const auto expected = off_model.apply(record, false);
                    StepResult result;
                    try {
                        result = on_model.apply(record, false);
                        board.observe(record, result, on_model.snapshot(), true);
                        metrics.observe(result);
                    } catch (const std::exception& e) {
                        throw std::runtime_error(context + ": " + e.what());
                    }
                    check(result.read_bytes == expected.read_bytes, context + ": read bytes differ at seq " +
                          std::to_string(record.seq));
                    if (on.clean_eviction == CleanEviction::Notify)
                        for (const auto& e : result.events) {
                            if (e.kind == EventKind::GetS && e.found_entry &&
                                e.found_entry->state == DirectoryState::S && (e.found_entry->mask >> e.agent) & 1)
                                ++sharer_rereads;
                            if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI) sweep_probe = e.sweep;
                            if (e.kind == EventKind::ProbeDone && e.empty_probe && !sweep_probe) ++empty_line_probes;
                        }
                }
                const ReplayResult run{metrics.counters(), metrics.v4_counters(), records.size(), on_model.snapshot(),
                                       metrics.model_only_counters()};
                check_traffic_totals(on, run, context);
                const auto& c = run.counters;
                const auto& b = run.model_only_counters->bypass;
                check(c.cache_data_misses + c.cache_permission_misses == c.directory_demand_lookups + b.bypassed_misses,
                      context + ": lookups plus bypassed misses");
                check(empty_line_probes <= b.bypass_stale_probes, context + ": an empty probe not counted as stale");
                ++passed;
                if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                total.bypassed_misses += b.bypassed_misses;
                total.bypass_grants += b.bypass_grants;
                total.bypass_grants_refused += b.bypass_grants_refused;
                total.bypass_revocations.split += b.bypass_revocations.split;
                total.bypass_revocations.region_replacement += b.bypass_revocations.region_replacement;
                total.bypass_stale_probes += b.bypass_stale_probes;
                total.bypass_sweep_probes += b.bypass_sweep_probes;
                total.bypass_unseen_releases += b.bypass_unseen_releases;
                total.bypass_table_evictions += b.bypass_table_evictions;
            }
    for (const auto& item : model_only_counter_values({{}, {}, 0, 0, total, {}}))
        if (item.first.compare(0, 7, "bypass.") == 0)
            check(item.second > 0, "never exercised by the generated traces: " + item.first);
    check(sharer_rereads > 0, "no notify GetS from an agent already in its S line entry's mask");
    check(passed > 1000, "too few runs passed: " + std::to_string(passed) + ", skipped " + std::to_string(skipped));
}

Config config_file(const std::string& name) {
    std::ifstream file(config_path(name));
    check(file.is_open(), "cannot open " + config_path(name));
    return parse_config(file);
}
Config sectored_config(Config config) {
    config.region_entry = RegionEntryFormat::Sectored;
    return config;
}
Config with_mode(Config config, Mode mode) {
    config.mode = mode;
    return config;
}
using Counts = std::map<std::string, std::uint64_t>;
Counts with(Counts counts, const Counts& changes) {
    for (const auto& item : changes) counts[item.first] = item.second;
    return counts;
}

// Each record's events, applying the trace to a model with the scoreboard's full check.
std::vector<StepResult> trace_steps(const Config& config, const std::string& trace) {
    std::ifstream file("workloads/tests/" + trace + "-v1.trace");
    check(file.is_open(), "cannot open " + trace);
    CoherenceModel model(config);
    ByteScoreboard board(config);
    std::vector<StepResult> steps;
    for (const auto& record : parse_trace(file, config)) {
        steps.push_back(model.apply(record, false));
        board.observe(record, steps.back(), model.snapshot(), true);
    }
    return steps;
}
std::vector<std::pair<std::uint32_t, std::uint64_t>> agent_lines(const StepResult& step, EventKind kind) {
    std::vector<std::pair<std::uint32_t, std::uint64_t>> found;
    for (const auto& e : step.events)
        if (e.kind == kind) found.emplace_back(e.agent, e.line);
    return found;
}

// Hand-derived counts from workloads/tests/README.md (Sectored region), made
// from the specification before the model had sectored entries. Each runs on
// its config with region_entry: sectored. A "line" case is the README's line
// column: the same config with mode: line, equal but for the table peaks. A
// coarse column lists only some counters, so only those are checked.
void sectored_trace_replay() {
    const auto sectored = [](const std::string& name) { return sectored_config(config_file(name)); };
    const auto line = [](const std::string& name) { return with_mode(config_file(name), Mode::Line); };
    auto silent_exclusive = config_file("region-silent");
    silent_exclusive.read_grant = ReadGrant::Exclusive;
    const Counts unused{{"read_ops", 1}, {"write_ops", 4}, {"cache_read_hits", 1}, {"cache_write_hits", 1},
                        {"cache_data_misses", 3}, {"directory_demand_lookups", 3}, {"memory_line_reads", 3},
                        {"data_miss_causes.cold", 3}, {"peak_region_entries_live", 1}};
    const Counts neighbor{{"read_ops", 1}, {"write_ops", 4}, {"cache_write_hits", 1}, {"cache_data_misses", 3},
                          {"cache_permission_misses", 1}, {"directory_demand_lookups", 4}, {"memory_line_reads", 4},
                          {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1}, {"downgraded_lines", 1},
                          {"invalidated_lines.coherence", 1}, {"data_miss_causes.cold", 3},
                          {"permission_miss_causes.coherence", 1}, {"peak_region_entries_live", 1}};
    const Counts no_promotion{{"read_ops", 3}, {"write_ops", 2}, {"cache_data_misses", 3},
                              {"cache_permission_misses", 2}, {"directory_demand_lookups", 5},
                              {"memory_line_reads", 5}, {"invalidated_lines.coherence", 1},
                              {"data_miss_causes.cold", 3}, {"permission_miss_causes.shared_grant", 2},
                              {"peak_region_entries_live", 1}};
    const auto no_promotion_permission = with(no_promotion, {{"memory_line_reads", 3}, {"permission_only_grants", 2}});
    const Counts grant_shared{{"read_ops", 2}, {"write_ops", 4}, {"cache_write_hits", 1}, {"cache_data_misses", 3},
                              {"cache_permission_misses", 2}, {"directory_demand_lookups", 5},
                              {"memory_line_reads", 5}, {"memory_line_writes", 1},
                              {"dirty_writeback_lines.coherence", 1}, {"downgraded_lines", 1},
                              {"invalidated_lines.coherence", 1}, {"data_miss_causes.cold", 3},
                              {"permission_miss_causes.shared_grant", 2}, {"peak_region_entries_live", 1}};
    const auto grant_exclusive = with(grant_shared, {{"cache_write_hits", 2}, {"cache_permission_misses", 1},
                                                     {"directory_demand_lookups", 4}, {"memory_line_reads", 4},
                                                     {"permission_miss_causes.shared_grant", 0},
                                                     {"permission_miss_causes.sharer_present", 1}});
    const Counts releases{{"read_ops", 10}, {"write_ops", 2}, {"cache_data_misses", 12},
                          {"directory_demand_lookups", 12}, {"memory_line_reads", 12},
                          {"directory_release_lookups", 8}, {"memory_line_writes", 2}, {"downgraded_lines", 1},
                          {"invalidated_lines.cache_replacement", 8}, {"dirty_writeback_lines.coherence", 1},
                          {"dirty_writeback_lines.cache_replacement", 1}, {"data_miss_causes.cold", 11},
                          {"data_miss_causes.cache_replacement", 1}, {"peak_region_entries_live", 2}};
    const Counts replacement{{"read_ops", 3}, {"write_ops", 1}, {"cache_data_misses", 4},
                             {"directory_demand_lookups", 4}, {"memory_line_reads", 4}, {"memory_line_writes", 1},
                             {"dirty_writeback_lines.directory_replacement", 1},
                             {"invalidated_lines.directory_replacement", 3}, {"region_directory_evictions", 2},
                             {"data_miss_causes.cold", 3}, {"data_miss_causes.directory_replacement", 1},
                             {"peak_region_entries_live", 1}};
    const Counts forward{{"read_ops", 2}, {"write_ops", 4}, {"cache_write_hits", 1}, {"cache_data_misses", 5},
                         {"directory_demand_lookups", 5}, {"memory_line_reads", 2}, {"memory_line_writes", 2},
                         {"downgraded_lines", 2}, {"invalidated_lines.coherence", 1},
                         {"dirty_writeback_lines.coherence", 2}, {"forwarded_lines", 3}, {"data_miss_causes.cold", 4},
                         {"data_miss_causes.coherence", 1}, {"peak_region_entries_live", 1}};
    const Counts silent{{"read_ops", 5}, {"write_ops", 1}, {"cache_read_hits", 2}, {"cache_data_misses", 4},
                        {"directory_demand_lookups", 4}, {"memory_line_reads", 4},
                        {"invalidated_lines.cache_replacement", 1}, {"silent_evictions", 1},
                        {"empty_probe_targets", 1}, {"data_miss_causes.cold", 4}, {"peak_region_entries_live", 1}};
    const Counts silent_excl{{"read_ops", 6}, {"write_ops", 1}, {"cache_data_misses", 6},
                             {"cache_permission_misses", 1}, {"directory_demand_lookups", 7}, {"memory_line_reads", 7},
                             {"invalidated_lines.cache_replacement", 3}, {"silent_evictions", 3},
                             {"empty_probe_targets", 2}, {"data_miss_causes.cold", 5},
                             {"data_miss_causes.cache_replacement", 1}, {"permission_miss_causes.sharer_present", 1},
                             {"peak_region_entries_live", 1}};
    const Counts sharers{{"read_ops", 4}, {"write_ops", 3}, {"cache_write_hits", 1}, {"cache_data_misses", 5},
                         {"cache_permission_misses", 1}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
                         {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1}, {"downgraded_lines", 1},
                         {"invalidated_lines.coherence", 2}, {"data_miss_causes.cold", 4},
                         {"data_miss_causes.coherence", 1}, {"permission_miss_causes.shared_grant", 1},
                         {"peak_region_entries_live", 1}};
    const auto line_peak = [](const Counts& counts, std::uint64_t peak) {
        return with(counts, {{"peak_region_entries_live", 0}, {"peak_line_entries_live", peak}});
    };
    const Counts no_promotion_default_messages{
        {"GetS", 3}, {"GetM", 2}, {"GrantS", 3}, {"GrantM", 2}, {"ProbeI", 1}, {"ProbeDone", 1}, {"Commit", 5},
        {"CommitAck", 5}, {"MemRead", 5}, {"MemData", 5}, {"total.coherence", 32}};
    const Links no_promotion_default_links{
        {"cache_to_directory", {11, 110, 0, 110}}, {"directory_to_cache", {11, 110, 320, 430}},
        {"directory_to_memory", {5, 50, 0, 50}}, {"memory_to_directory", {5, 50, 320, 370}}};
    const Counts no_promotion_permission_messages{
        {"GetS", 3}, {"Upgrade", 2}, {"GrantS", 3}, {"GrantM", 2}, {"ProbeI", 1}, {"ProbeDone", 1}, {"Commit", 5},
        {"CommitAck", 5}, {"MemRead", 3}, {"MemData", 3}, {"total.coherence", 28}};
    const Links no_promotion_permission_links{
        {"cache_to_directory", {11, 110, 0, 110}}, {"directory_to_cache", {11, 110, 192, 302}},
        {"directory_to_memory", {3, 30, 0, 30}}, {"memory_to_directory", {3, 30, 192, 222}}};
    const Counts forward_messages{
        {"GetS", 2}, {"GetM", 3}, {"GrantM", 2}, {"ProbeS", 2}, {"ProbeI", 1}, {"ProbeData", 2}, {"ProbeDone", 3},
        {"FwdData", 3}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 2}, {"MemData", 2}, {"MemWrite", 2},
        {"MemAck", 2}, {"total.coherence", 36}};
    const Links forward_links{
        {"cache_to_directory", {15, 150, 128, 278}}, {"directory_to_cache", {10, 100, 128, 228}},
        {"cache_to_cache", {3, 30, 192, 222}}, {"directory_to_memory", {4, 40, 128, 168}},
        {"memory_to_directory", {4, 40, 128, 168}}};
    const Counts silent_messages{
        {"GetS", 3}, {"GetM", 1}, {"GrantS", 3}, {"GrantM", 1}, {"ProbeI", 1}, {"ProbeDone", 1}, {"Commit", 4},
        {"CommitAck", 4}, {"MemRead", 4}, {"MemData", 4}, {"total.coherence", 26}};
    const Links silent_links{
        {"cache_to_directory", {9, 90, 0, 90}}, {"directory_to_cache", {9, 90, 256, 346}},
        {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}};
    const Counts silent_exclusive_messages{
        {"GetS", 6}, {"GetM", 1}, {"GrantS", 1}, {"GrantM", 6}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeDone", 2},
        {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 7}, {"MemData", 7}, {"total.coherence", 46}};
    const Links silent_exclusive_links{
        {"cache_to_directory", {16, 160, 0, 160}}, {"directory_to_cache", {16, 160, 448, 608}},
        {"directory_to_memory", {7, 70, 0, 70}}, {"memory_to_directory", {7, 70, 448, 518}}};
    const std::vector<HandCount> cases{
        {"sectored-unused-line", "region-default", sectored("region-default"), unused, {}, {}},
        {"sectored-unused-line", "region-default, line", line("region-default"), line_peak(unused, 3), {}, {}},
        {"sectored-read-dirty-neighbor", "region-default", sectored("region-default"), neighbor, {}, {}},
        {"sectored-read-dirty-neighbor", "region-default, line", line("region-default"), line_peak(neighbor, 2),
         {}, {}},
        {"sectored-no-promotion", "region-default", sectored("region-default"), no_promotion,
         no_promotion_default_messages, no_promotion_default_links},
        {"sectored-no-promotion", "region-default, line", line("region-default"), line_peak(no_promotion, 2),
         no_promotion_default_messages, no_promotion_default_links},
        {"sectored-no-promotion", "region-permission", sectored("region-permission"), no_promotion_permission,
         no_promotion_permission_messages, no_promotion_permission_links},
        {"sectored-no-promotion", "region-permission, line", line("region-permission"),
         line_peak(no_promotion_permission, 2), no_promotion_permission_messages, no_promotion_permission_links},
        {"sectored-unused-line-grant", "region-default", sectored("region-default"), grant_shared, {}, {}},
        {"sectored-unused-line-grant", "region-default, line", line("region-default"), line_peak(grant_shared, 2),
         {}, {}},
        {"sectored-unused-line-grant", "region-exclusive", sectored("region-exclusive"), grant_exclusive, {}, {}},
        {"sectored-unused-line-grant", "region-exclusive, line", line("region-exclusive"),
         line_peak(grant_exclusive, 2), {}, {}},
        {"sectored-releases", "region-evict", sectored("region-evict"), releases, {}, {}},
        {"sectored-releases", "region-evict, line", line("region-evict"), line_peak(releases, 4), {}, {}},
        {"sectored-entry-replacement", "region-one-entry", sectored("region-one-entry"), replacement,
         {{"GetS", 3}, {"GetM", 1}, {"GrantS", 3}, {"GrantM", 1}, {"ProbeI", 3}, {"ProbeData", 1}, {"ProbeDone", 3},
          {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 4}, {"MemData", 4}, {"MemWrite", 1}, {"MemAck", 1},
          {"ProbeI.directory_replacement", 3}, {"ProbeData.directory_replacement", 1},
          {"ProbeDone.directory_replacement", 3}, {"MemWrite.directory_replacement", 1},
          {"MemAck.directory_replacement", 1}, {"total.directory_replacement", 9}, {"total.coherence", 24}},
         {}},
        {"sectored-forward", "region-forward", sectored("region-forward"), forward, forward_messages, forward_links},
        {"sectored-forward", "region-forward, line", line("region-forward"), line_peak(forward, 2), forward_messages,
         forward_links},
        {"sectored-silent", "region-silent", sectored("region-silent"), silent, silent_messages, silent_links},
        {"sectored-silent", "region-silent, line", line("region-silent"), line_peak(silent, 3), silent_messages,
         silent_links},
        {"sectored-silent-exclusive", "region-silent, exclusive", sectored_config(silent_exclusive), silent_excl,
         silent_exclusive_messages, silent_exclusive_links},
        {"sectored-silent-exclusive", "region-silent, exclusive, line", with_mode(silent_exclusive, Mode::Line),
         line_peak(silent_excl, 4), silent_exclusive_messages, silent_exclusive_links},
        {"sectored-three-sharers", "region-a4", sectored("region-a4"), sharers, {}, {}},
        {"sectored-three-sharers", "region-a4, line", line("region-a4"), line_peak(sharers, 2), {}, {}},
    };
    // Test 10: the region traces with sectored entries; counters not listed are 0.
    const auto region = [&](const char* trace, const char* config, Counts counts) {
        return HandCount{trace, config, sectored(config), std::move(counts), {}, {}};
    };
    const std::vector<HandCount> replayed{
        region("region-read-sharing", "region-default",
               {{"read_ops", 2}, {"cache_data_misses", 2}, {"directory_demand_lookups", 2}, {"memory_line_reads", 2},
                {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 2}}),
        region("region-collateral-downgrade", "region-default",
               {{"read_ops", 3}, {"write_ops", 1}, {"cache_data_misses", 4}, {"directory_demand_lookups", 4},
                {"memory_line_reads", 4}, {"memory_line_writes", 1}, {"downgraded_lines", 1},
                {"dirty_writeback_lines.coherence", 1}, {"peak_region_entries_live", 1},
                {"data_miss_causes.cold", 4}}),
        region("region-false-invalidation", "region-default",
               {{"read_ops", 3}, {"write_ops", 1}, {"cache_data_misses", 3}, {"cache_permission_misses", 1},
                {"directory_demand_lookups", 4}, {"memory_line_reads", 4}, {"invalidated_lines.coherence", 1},
                {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 3},
                {"permission_miss_causes.shared_grant", 1}}),
        region("region-upgrade-promotion", "region-default",
               {{"read_ops", 2}, {"write_ops", 2}, {"cache_data_misses", 2}, {"cache_permission_misses", 2},
                {"directory_demand_lookups", 4}, {"memory_line_reads", 4}, {"peak_region_entries_live", 1},
                {"data_miss_causes.cold", 2}, {"permission_miss_causes.shared_grant", 2}}),
        region("region-owner-miss", "region-default",
               {{"read_ops", 1}, {"write_ops", 2}, {"cache_data_misses", 2}, {"cache_permission_misses", 1},
                {"directory_demand_lookups", 3}, {"memory_line_reads", 3}, {"peak_region_entries_live", 1},
                {"data_miss_causes.cold", 2}, {"permission_miss_causes.shared_grant", 1}}),
        region("region-release", "region-evict",
               {{"read_ops", 5}, {"write_ops", 2}, {"cache_data_misses", 7}, {"directory_demand_lookups", 7},
                {"directory_release_lookups", 3}, {"memory_line_reads", 7},
                {"invalidated_lines.cache_replacement", 3}, {"peak_region_entries_live", 2},
                {"data_miss_causes.cold", 7}}),
        region("region-table-evict", "region-evict",
               {{"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5},
                {"memory_line_reads", 5}, {"memory_line_writes", 1}, {"invalidated_lines.directory_replacement", 3},
                {"dirty_writeback_lines.directory_replacement", 1}, {"region_directory_evictions", 2},
                {"peak_region_entries_live", 2}, {"data_miss_causes.cold", 4},
                {"data_miss_causes.directory_replacement", 1}}),
        region("region-boundary", "region-default",
               {{"read_ops", 2}, {"write_ops", 2}, {"cache_data_misses", 4}, {"directory_demand_lookups", 4},
                {"memory_line_reads", 4}, {"memory_line_writes", 2}, {"downgraded_lines", 2},
                {"dirty_writeback_lines.coherence", 2}, {"peak_region_entries_live", 2},
                {"data_miss_causes.cold", 4}}),
        region("region-last-dirty-release", "region-one-slot",
               {{"read_ops", 3}, {"write_ops", 2}, {"cache_data_misses", 4}, {"cache_permission_misses", 1},
                {"directory_demand_lookups", 5}, {"directory_release_lookups", 2}, {"memory_line_reads", 5},
                {"memory_line_writes", 2}, {"downgraded_lines", 1}, {"invalidated_lines.cache_replacement", 2},
                {"dirty_writeback_lines.coherence", 1}, {"dirty_writeback_lines.cache_replacement", 1},
                {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 4},
                {"permission_miss_causes.shared_grant", 1}}),
        region("region-write-miss-promotion", "region-default",
               {{"read_ops", 3}, {"write_ops", 2}, {"cache_data_misses", 4}, {"cache_permission_misses", 1},
                {"directory_demand_lookups", 5}, {"memory_line_reads", 5}, {"memory_line_writes", 1},
                {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"peak_region_entries_live", 1},
                {"data_miss_causes.cold", 4}, {"permission_miss_causes.shared_grant", 1}}),
        region("region-reverse-dirty", "region-default",
               {{"read_ops", 4}, {"write_ops", 4}, {"cache_read_hits", 2}, {"cache_data_misses", 5},
                {"cache_permission_misses", 1}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
                {"memory_line_writes", 1}, {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1},
                {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 5},
                {"permission_miss_causes.shared_grant", 1}}),
        region("region-requester-victim", "region-one-entry",
               {{"read_ops", 3}, {"write_ops", 2}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5},
                {"memory_line_reads", 5}, {"memory_line_writes", 2}, {"invalidated_lines.directory_replacement", 3},
                {"dirty_writeback_lines.directory_replacement", 2}, {"region_directory_evictions", 2},
                {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 4},
                {"data_miss_causes.directory_replacement", 1}}),
        region("region-sets-conflict", "region-sets-rr",
               {{"read_ops", 9}, {"cache_read_hits", 1}, {"cache_data_misses", 8}, {"directory_demand_lookups", 8},
                {"memory_line_reads", 8}, {"directory_release_lookups", 2},
                {"invalidated_lines.cache_replacement", 2}, {"invalidated_lines.directory_replacement", 2},
                {"region_directory_evictions", 1}, {"peak_region_entries_live", 4}, {"data_miss_causes.cold", 7},
                {"data_miss_causes.cache_replacement", 1}}),
        region("region-sets-conflict", "region-sets-plru",
               {{"read_ops", 9}, {"cache_read_hits", 2}, {"cache_data_misses", 7}, {"directory_demand_lookups", 7},
                {"memory_line_reads", 7}, {"directory_release_lookups", 1},
                {"invalidated_lines.cache_replacement", 1}, {"invalidated_lines.directory_replacement", 1},
                {"region_directory_evictions", 1}, {"peak_region_entries_live", 4}, {"data_miss_causes.cold", 7}}),
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    for (const auto& test : replayed) compare_hand_count(test, mismatches);
    // The coarse columns, for contrast: only the counters they list.
    const std::vector<std::pair<const char*, Counts>> coarse{
        {"sectored-unused-line",
         {{"cache_read_hits", 0}, {"cache_write_hits", 0}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5},
          {"memory_line_reads", 5}, {"memory_line_writes", 3}, {"dirty_writeback_lines.coherence", 3},
          {"invalidated_lines.coherence", 3}, {"false_invalidated_lines", 3}, {"peak_region_entries_live", 1}}},
        {"sectored-read-dirty-neighbor",
         {{"cache_write_hits", 1}, {"cache_data_misses", 3}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 4}, {"memory_line_reads", 4}, {"memory_line_writes", 2},
          {"dirty_writeback_lines.coherence", 2}, {"downgraded_lines", 2}, {"collateral_downgraded_lines", 1},
          {"invalidated_lines.coherence", 1}, {"false_invalidated_lines", 1}}},
        {"sectored-no-promotion",
         {{"cache_write_hits", 1}, {"cache_data_misses", 3}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 4}, {"memory_line_reads", 4}, {"invalidated_lines.coherence", 1}}}};
    for (const auto& item : coarse) {
        const auto config = config_file("region-default");
        std::ifstream trace_file(std::string("workloads/tests/") + item.first + "-v1.trace");
        const auto counters = scalar_counters(replay(config, parse_trace(trace_file, config)));
        for (const auto& want : item.second)
            if (counters.at(want.first) != want.second)
                mismatches += std::string(item.first) + " on region-default, coarse: " + want.first + ": hand " +
                              std::to_string(want.second) + ", model " + std::to_string(counters.at(want.first)) + "\n";
    }
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // Probe order and scope, and the replacement walk after seq 2.
    const auto sharer_steps = trace_steps(sectored("region-a4"), "sectored-three-sharers");
    CHECK((agent_lines(sharer_steps.at(4), EventKind::ProbeI) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{1, 0x1000}, {2, 0x1000}}));
    const auto victim_steps = trace_steps(sectored("region-one-entry"), "sectored-entry-replacement");
    CHECK((agent_lines(victim_steps.at(2), EventKind::ProbeI) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{0, 0x1000}, {1, 0x1000}}));
    CHECK((agent_lines(victim_steps.at(2), EventKind::Invalidate) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{0, 0x1000}, {1, 0x1040}}));
    Metrics after_seq2(sectored("region-one-entry"));
    for (std::size_t seq = 0; seq <= 2; ++seq) after_seq2.observe(victim_steps.at(seq));
    const auto& c = after_seq2.counters();
    CHECK(c.invalidated_lines.directory_replacement == 2 && c.dirty_writeback_lines.directory_replacement == 1 &&
          c.region_directory_evictions == 1 && c.false_invalidated_lines == 0);
    // The forwarded GetM's probe covers G0 alone, so the dirty G1 stays put.
    const auto forward_steps = trace_steps(sectored("region-forward"), "sectored-forward");
    CHECK((agent_lines(forward_steps.at(2), EventKind::ProbeI) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{0, 0x1000}}));
    CHECK(count(forward_steps.at(2), EventKind::ProbeData) == 0 && count(forward_steps.at(2), EventKind::FwdData) == 1);
    // rr's victim P names the accel for P0 and P1; plru's victim Q names the CPU for Q1.
    const auto rr_steps = trace_steps(sectored("region-sets-rr"), "region-sets-conflict");
    CHECK((agent_lines(rr_steps.at(8), EventKind::ProbeI) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{1, 0x1300}}));
    CHECK((agent_lines(rr_steps.at(8), EventKind::Invalidate) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{1, 0x1300}, {1, 0x1340}}));
    const auto plru_steps = trace_steps(sectored("region-sets-plru"), "region-sets-conflict");
    CHECK((agent_lines(plru_steps.at(8), EventKind::ProbeI) ==
           std::vector<std::pair<std::uint32_t, std::uint64_t>>{{0, 0x1500}}));
}

// The caches of two runs agree slot by slot, replacement state included.
bool same_caches(const ModelSnapshot& a, const ModelSnapshot& b) {
    if (a.caches.size() != b.caches.size()) return false;
    for (std::size_t agent = 0; agent < a.caches.size(); ++agent) {
        const auto& x = a.caches[agent];
        const auto& y = b.caches[agent];
        if (x.replacement.next_way != y.replacement.next_way || x.replacement.tree != y.replacement.tree ||
            x.slots.size() != y.slots.size())
            return false;
        for (std::size_t slot = 0; slot < x.slots.size(); ++slot) {
            const auto& p = x.slots[slot];
            const auto& q = y.slots[slot];
            if (p.state != q.state || p.dirty != q.dirty || p.line != q.line || p.data != q.data) return false;
        }
    }
    return true;
}

// Every counter of two runs, traffic included, but for the pool's peak, which
// a run on two tables never counts. The shared counters come separately so the
// caller can first clear or rename the table peaks.
bool same_counts(const Counters& a, const Counters& b, const Metrics& run_a, const Metrics& run_b) {
    const auto model_only = [](const Metrics& run) {
        auto values = model_only_counter_values(run.model_only_counters());
        values.erase(std::remove_if(values.begin(), values.end(), [](const std::pair<std::string, std::uint64_t>& v) {
            return v.first == "dual_variant.pool_peak_entries_live";
        }), values.end());
        return values;
    };
    const auto& x = run_a.v4_counters();
    const auto& y = run_b.v4_counters();
    const auto same = [](const TrafficCounts& p, const TrafficCounts& q) {
        return p.messages == q.messages && p.control_bytes == q.control_bytes && p.payload_bytes == q.payload_bytes &&
               p.logical_bytes == q.logical_bytes;
    };
    for (std::size_t op = 0; op < opcode_count; ++op)
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause)
            if (!same(x.traffic_by_opcode[op][cause], y.traffic_by_opcode[op][cause])) return false;
    for (std::size_t link = 0; link < link_count; ++link)
        if (!same(x.traffic_by_link[link], y.traffic_by_link[link])) return false;
    return fields(a) == fields(b) && x.invalidated_lines_software == y.invalidated_lines_software &&
           x.dirty_writeback_lines_software == y.dirty_writeback_lines_software &&
           x.forwarded_lines == y.forwarded_lines && x.permission_only_grants == y.permission_only_grants &&
           x.silent_evictions == y.silent_evictions && x.empty_probe_targets == y.empty_probe_targets &&
           model_only(run_a) == model_only(run_b);
}

std::uint64_t power_of_two_at_least(std::uint64_t n) {
    std::uint64_t p = 1;
    while (p < n) p *= 2;
    return p;
}

// The probes a record sends, in order. Line and region probes compare equal
// when they name the same line, as a REGION probe does at R = 1.
std::vector<std::tuple<EventKind, std::uint32_t, std::uint64_t, Cause>> probes(const StepResult& step) {
    std::vector<std::tuple<EventKind, std::uint32_t, std::uint64_t, Cause>> found;
    for (const auto& e : step.events)
        if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI)
            found.emplace_back(e.kind, e.agent, e.line, e.cause);
    return found;
}

// Runs a trace on two configurations side by side, checking after every record
// that the read bytes, probe order, caches and counters agree; adjust(a, b) first
// edits copies of the two runs' shared counters. Returns false, running nothing, if
// the trace does not fit the first config or the first run fails (a negative
// test). Each run passes the invariants and the full scoreboard check.
bool lockstep(const std::string& trace_path, const Config& first, const Config& second, const std::string& context,
              const std::function<void(Counters&, Counters&)>& adjust) {
    std::ifstream trace_file(trace_path);
    std::vector<TraceRecord> records;
    try {
        records = parse_trace(trace_file, first);
        replay(first, records);
    } catch (const std::exception&) {
        return false;
    }
    CoherenceModel a(first), b(second);
    ByteScoreboard board_a(first), board_b(second);
    Metrics metrics_a(first), metrics_b(second);
    for (const auto& record : records) {
        const auto at = context + " seq " + std::to_string(record.seq);
        StepResult x, y;
        try {
            x = a.apply(record, false);
            board_a.observe(record, x, a.snapshot(), true);
            y = b.apply(record, false);
            board_b.observe(record, y, b.snapshot(), true);
        } catch (const std::exception& e) {
            throw std::runtime_error(at + ": " + e.what());
        }
        metrics_a.observe(x);
        metrics_b.observe(y);
        auto counters_a = metrics_a.counters(), counters_b = metrics_b.counters();
        adjust(counters_a, counters_b);
        check(x.read_bytes == y.read_bytes, at + ": read bytes differ");
        check(probes(x) == probes(y), at + ": probe order differs");
        check(same_caches(a.snapshot(), b.snapshot()), at + ": caches differ");
        check(same_counts(counters_a, counters_b, metrics_a, metrics_b), at + ": counters differ");
    }
    return true;
}

// Sectored region properties (docs/protocol.md, Sectored invariants) on every
// test trace and the generated random traces (DGC_REPLAY_TEST_TRACES):
// - every region config with sectored entries (2 and 4 agents, every option,
//   small tables), and region-silent with read_grant: exclusive: the invariants
//   and full scoreboard after every record; no demand probe, invalidation or
//   downgrade outside its target line; a cached line goes from S to M only by
//   its own record's grant; the counters 0010 makes 0 are 0. Summed over the
//   runs, replacements, empty probes, forwarded lines, Upgrades, sharer_present
//   misses and an owner's miss on its own M line (row "M, a") must all occur;
// - line equivalence with no replacement: each such run with fully associative
//   tables that hold every unit the trace touches equals a line-mode run after
//   every record, probe order included, but for the two table peaks, and
//   neither run evicts;
// - line equivalence at R = 1: every line config run sectored with
//   region_lines 1 and the line table's entries and ways equals the line run
//   after every record, the line table's peak and evictions under the region names;
// - region_entry is inactive outside region mode: every line, dual and
//   software config run with sectored equals its coarse run after every record.
void sectored_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) traces.push_back(path);
    std::vector<std::pair<std::string, Config>> region_configs;
    for (const auto& path : files("configs/region", ".yml")) {
        std::ifstream config_file(path);
        region_configs.emplace_back(path, parse_config(config_file));
    }
    auto silent_exclusive = config_file("region-silent");
    silent_exclusive.read_grant = ReadGrant::Exclusive;
    region_configs.emplace_back(config_path("region-silent") + " with read_grant: exclusive", silent_exclusive);
    std::map<std::string, std::uint64_t> total;
    std::uint64_t passed = 0, equivalent = 0, single_line = 0;
    for (const auto& trace_path : traces) {
        for (const auto& item : region_configs) {
            std::ifstream trace_file(trace_path);
            const auto& coarse = item.second;
            const auto config = sectored_config(coarse);
            const auto context = trace_path + " on " + item.first + ", sectored";
            std::vector<TraceRecord> records;
            try {
                records = parse_trace(trace_file, coarse);
                replay(coarse, records);
            } catch (const std::exception&) {
                continue; // Too many agents for the config, or a negative test.
            }
            CoherenceModel model(config);
            ByteScoreboard board(config);
            Metrics metrics(config);
            std::set<std::uint64_t> lines, regions;
            for (const auto& record : records) {
                const auto at = context + " seq " + std::to_string(record.seq);
                const auto before = model.snapshot().caches;
                StepResult result;
                try {
                    result = model.apply(record, false);
                    board.observe(record, result, model.snapshot(), true);
                    metrics.observe(result);
                } catch (const std::exception& e) {
                    throw std::runtime_error(at + ": " + e.what());
                }
                const auto line = record.address - record.address % config.line_bytes;
                lines.insert(line);
                regions.insert(line - line % (config.line_bytes * config.region_lines));
                for (const auto& e : result.events) {
                    if ((e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI || e.kind == EventKind::Invalidate ||
                         e.kind == EventKind::Downgrade) && e.cause == Cause::Coherence)
                        check(e.line == e.target_line, at + ": a demand reached beyond its target line");
                    if ((e.kind == EventKind::GetS || e.kind == EventKind::GetM) && e.found_entry &&
                        e.found_entry->state == DirectoryState::M && e.found_entry->mask == (1u << e.agent))
                        ++total["owner misses on its own M line"];
                }
                const auto& after = model.snapshot().caches;
                for (std::uint32_t agent = 0; agent < config.agent_count; ++agent)
                    for (std::size_t slot = 0; slot < after[agent].slots.size(); ++slot)
                        if (before[agent].slots[slot].state == CacheState::S &&
                            after[agent].slots[slot].state == CacheState::M &&
                            before[agent].slots[slot].line == after[agent].slots[slot].line)
                            check(record.agent == agent && line == after[agent].slots[slot].line,
                                  at + ": a line went from S to M without its own grant");
            }
            const ReplayResult run{metrics.counters(), metrics.v4_counters(), records.size(), model.snapshot(),
                                   metrics.model_only_counters()};
            check_traffic_totals(config, run, context);
            const auto counters = scalar_counters(run);
            for (const auto* zero : {"false_invalidated_lines", "collateral_downgraded_lines",
                                     "data_miss_causes.false_invalidation", "permission_miss_causes.collateral_downgrade",
                                     "permission_miss_causes.region_sharer", "bypass_eligible_lookups",
                                     "owner_region_lookups", "peak_line_entries_live", "line_directory_evictions",
                                     "split_line_allocations", "split_owner_transfers"})
                check(counters.at(zero) == 0, context + ": " + zero + " is not 0");
            for (const auto* name : {"region_directory_evictions", "empty_probe_targets", "forwarded_lines",
                                     "permission_only_grants", "permission_miss_causes.sharer_present",
                                     "data_miss_causes.directory_replacement"})
                total[name] += counters.at(name);
            ++passed;

            auto big = config;
            big.directory_region_entries = big.directory_region_ways = power_of_two_at_least(regions.size());
            auto line_mode = with_mode(coarse, Mode::Line);
            line_mode.directory_line_entries = line_mode.directory_line_ways = power_of_two_at_least(lines.size());
            check(lockstep(trace_path, big, line_mode, context + " against line mode",
                           [](Counters& a, Counters& b) {
                               check(a.region_directory_evictions == 0 && b.line_directory_evictions == 0,
                                     "a fully associative table evicted");
                               a.peak_region_entries_live = b.peak_line_entries_live = 0;
                           }),
                  context + ": the fully associative run failed");
            ++equivalent;
        }
    }
    for (const auto& item : total) check(item.second > 0, "never exercised: " + item.first);
    for (const auto& trace_path : traces)
        for (auto config_path : files("configs/line", ".yml")) {
            std::ifstream config_file(config_path);
            const auto line_mode = parse_config(config_file);
            auto one_line = sectored_config(with_mode(line_mode, Mode::Region));
            one_line.region_lines = 1;
            one_line.directory_region_entries = line_mode.directory_line_entries;
            one_line.directory_region_ways = line_mode.directory_line_ways;
            const auto moved = [](Counters& line_counters, Counters&) {
                line_counters.peak_region_entries_live = line_counters.peak_line_entries_live;
                line_counters.region_directory_evictions = line_counters.line_directory_evictions;
                line_counters.peak_line_entries_live = line_counters.line_directory_evictions = 0;
            };
            if (lockstep(trace_path, line_mode, one_line, trace_path + " on " + config_path + " against R = 1", moved))
                ++single_line;
        }
    // Outside region mode. Of the counters sectored entries change, only
    // bypass_eligible_lookups is ever nonzero there (dual under silent), so
    // some such run must have it.
    std::vector<std::string> inactive_configs{"configs/default.yml"};
    for (const auto* mode : {"line", "dual", "software"}) {
        const auto more = files(std::string("configs/") + mode, ".yml");
        inactive_configs.insert(inactive_configs.end(), more.begin(), more.end());
    }
    std::uint64_t inactive = 0, bypass_eligible = 0;
    for (const auto& trace_path : files("workloads/tests", ".trace"))
        for (const auto& config_path : inactive_configs) {
            std::ifstream config_file(config_path);
            const auto coarse = parse_config(config_file);
            if (!lockstep(trace_path, coarse, sectored_config(coarse), trace_path + " on " + config_path + " sectored",
                          [](Counters&, Counters&) {}))
                continue;
            ++inactive;
            if (coarse.mode == Mode::Dual && coarse.clean_eviction == CleanEviction::Silent) {
                std::ifstream trace_file(trace_path);
                bypass_eligible +=
                    replay(coarse, parse_trace(trace_file, coarse)).model_only_counters->bypass_eligible_lookups;
            }
        }
    check(bypass_eligible > 0, "no bypass-eligible lookup in a dual run with sectored set");
    check(passed > 1000 && equivalent == passed && single_line > 1000 && inactive > 1000,
          "too few runs passed: " + std::to_string(passed) + " sectored, " + std::to_string(single_line) +
              " at R = 1, " + std::to_string(inactive) + " outside region mode");
}

// Every miss has exactly one cause, on every test trace and every run
// configuration. Pairs the model rejects (an agent count the trace does not
// fit, software-mode traces without handoffs, the negative tests) are skipped,
// unless the metrics layer raised the error.
Config merge_on(Config config) {
    config.dual_merge = DualMerge::Lazy;
    return config;
}
Config with_pool(Config config, std::uint64_t entries, std::uint64_t ways) {
    config.dual_pool_entries = entries;
    config.dual_pool_ways = ways;
    return config;
}

// Only the listed scalar counters of a run, for the README's partial columns.
void compare_listed(const std::string& trace, const std::string& label, const Config& config, const Counts& want,
                    std::string& mismatches) {
    std::ifstream file("workloads/tests/" + trace + "-v1.trace");
    check(file.is_open(), "cannot open " + trace);
    const auto counters = scalar_counters(replay(config, parse_trace(file, config)));
    for (const auto& item : want)
        if (counters.at(item.first) != item.second)
            mismatches += trace + " on " + label + ": " + item.first + ": hand " + std::to_string(item.second) +
                          ", model " + std::to_string(counters.at(item.first)) + "\n";
}

// The stale-owner mark behind bypass_stale_probes through a lazy merge
// (docs/metrics.md, Dual variant counters), on dual-small-l with merge, the
// bypass, and a 1-line accel cache. Expected values come from the spec, not
// from a README hand count. G0 0x1000 and K0 0x1200 share the CPU's set 0.
// Seq 0-1: the CPU gets G and H granted (G0, H0). Seq 2: the accel's read of
// G1 splits granted G with G1's bit clear; the CPU holds no G1, so the probe
// is stale (1) and the CPU stays registered for G1 only by that split. Seq 3:
// the accel releases G1 (S, {CPU}) and reads H0, a split whose victim, G1's
// entry, merges into revoked G: the mark moves into G1's bit.
// - Continues: seq 4, the accel reads G1 again: a split of the merged bit, so
//   its ProbeS to the CPU, which holds nothing, counts once (2).
// - Ends: seq 4, the CPU's read of K0 replaces G0, whose last-line release
//   frees G and with it the mark; seq 5 re-grants G (G2); seq 6, the accel's
//   read of G1 splits granted G with the bit clear: its probe counts once (2),
//   not twice.
// - Ends at a replacement (two region slots): seq 4, the accel's read of M0
//   releases H0 and sweeps revoked G (the CPU's G0 goes; G1 holds nothing):
//   the mark ends with G. Seq 5, the CPU's read of G2 sweeps revoked H, where
//   the CPU holds only the masked H0 (an empty target), and re-grants G. Seq 6,
//   the accel's read of G1 splits G with the bit clear (2, not 3); its victim,
//   H0's entry, S, {CPU}, has no region entry left, so it is probed.
void merged_stale_owner() {
    auto config = merge_on(config_file("dual-small-l"));
    config.accel_cache_lines = config.cache_ways = 1;
    config.owner_bypass_entries = config.owner_bypass_ways = 4;
    auto two_regions = config;
    two_regions.directory_region_entries = two_regions.directory_region_ways = 2;
    const std::string start = "DGTRACE 1\n0 0 READ 0x1000 8 - -\n1 0 READ 0x1100 8 - -\n"
                              "2 1 READ 0x1040 8 - -\n3 1 READ 0x1100 8 - -\n";
    struct Run {
        std::string name, records;
        Config config;
        std::uint64_t empty_probes, merges, sweeps;
    };
    const std::vector<Run> runs{
        {"continues", start + "4 1 READ 0x1040 8 - -\n", config, 2, 2, 0},
        {"ends when freed", start + "4 0 READ 0x1200 8 - -\n5 0 READ 0x1080 8 - -\n6 1 READ 0x1040 8 - -\n",
         config, 2, 2, 0},
        {"ends when replaced", start + "4 1 READ 0x1300 8 - -\n5 0 READ 0x1080 8 - -\n6 1 READ 0x1040 8 - -\n",
         two_regions, 3, 1, 2}};
    for (const auto& run : runs) {
        std::istringstream text(run.records);
        const auto result = replay(run.config, parse_trace(text, run.config));
        const auto& b = result.model_only_counters->bypass;
        const auto& v = result.model_only_counters->dual_variant;
        check(b.bypass_stale_probes == 2 && result.v4_counters.empty_probe_targets == run.empty_probes &&
                  v.line_entry_merges == run.merges && b.bypass_sweep_probes == run.sweeps,
              "merged stale owner, " + run.name + ": stale probes " + std::to_string(b.bypass_stale_probes) +
                  ", empty probes " + std::to_string(result.v4_counters.empty_probe_targets) + ", merges " +
                  std::to_string(v.line_entry_merges) + ", sweeps " + std::to_string(b.bypass_sweep_probes));
    }
}

// The pool's touch order (docs/protocol.md, Shared pool: a demand touches the
// region entry, then the line entry), on dual-default with a 4-slot one-set pool
// under tree_plru. Hand-derived from the spec; ways fill in order while one is
// invalid. Seq 0-2: G in way 0 (G0, G1 present), H in way 1 (H0). Seq 3: the
// accel's read of G1 splits G (touch way 0) and takes free way 2 for G1's line
// entry; G keeps G0. Seq 4: K in way 3. Seq 5: the
// CPU's H1 sets H's bit and touches way 1, so the tree points at way 2. Seq 6:
// the CPU's write of G1 finds G's entry and G1's line entry: touching way 0
// then way 2 leaves the tree at way 1 (touching only way 2 would leave it at
// way 0). Seq 7: the accel's read of M0 replaces H, two present lines, so
// invalidated_lines.directory_replacement is 2 (1 if G were the victim).
void pool_touch_order() {
    auto config = with_pool(config_file("dual-default"), 4, 4);
    config.replacement = Replacement::TreePlru;
    std::istringstream text("DGTRACE 1\n0 0 READ 0x1000 8 - -\n1 0 READ 0x1040 8 - -\n2 0 READ 0x1100 8 - -\n"
                            "3 1 READ 0x1040 8 - -\n4 1 READ 0x1200 8 - -\n5 0 READ 0x1140 8 - -\n"
                            "6 0 WRITE 0x1040 8 0x1 -\n7 1 READ 0x1300 8 - -\n");
    const auto counters = scalar_counters(replay(config, parse_trace(text, config)));
    check(counters.at("invalidated_lines.directory_replacement") == 2 &&
              counters.at("region_directory_evictions") == 1 && counters.at("line_directory_evictions") == 0,
          "pool touch order: directory_replacement invalidations " +
              std::to_string(counters.at("invalidated_lines.directory_replacement")) + ", hand 2");
}

// The stale-owner mark behind bypass_stale_probes with merge and the bypass
// (the x09 trace is the hand-counted dual-variant-merged-mark-split). Regression
// value from the model under the current reading of docs/metrics.md (Dual
// variant counters), not an independent hand count: freeing one region entry
// ends only the merged marks in that region.
void merged_stale_owner_regressions() {
    auto other_regions = merge_on(config_file("dual-small-l"));
    other_regions.region_lines = 8;
    other_regions.cpu_cache_lines = other_regions.accel_cache_lines = other_regions.cache_ways = 4;
    other_regions.replacement = Replacement::TreePlru;
    other_regions.upgrade_grant = UpgradeGrant::Permission;
    other_regions.owner_bypass_entries = 8;
    other_regions.owner_bypass_ways = 4;
    const std::vector<std::tuple<std::string, Config, std::string, std::uint64_t>> runs{
        {"free of another region", other_regions,
         "DGTRACE 1\n0 0 READ 0x1c30 8 - -\n1 1 READ 0x1c40 8 - -\n2 1 READ 0x1ff8 8 - -\n3 1 READ 0x1e28 8 - -\n"
         "4 0 READ 0x2638 8 - -\n5 1 WRITE 0x1e68 8 0x4cb43ba733ca95eb -\n6 0 READ 0x22e8 8 - -\n"
         "7 1 READ 0x1c10 8 - -\n8 0 READ 0x2048 8 - -\n9 1 READ 0x1c58 8 - -\n", 2}};
    for (const auto& run : runs) {
        std::istringstream text(std::get<2>(run));
        const auto result = replay(std::get<1>(run), parse_trace(text, std::get<1>(run)));
        const auto stale = result.model_only_counters->bypass.bypass_stale_probes;
        check(stale == std::get<3>(run), "merged stale owner, " + std::get<0>(run) + ": stale probes " +
                                              std::to_string(stale) + ", regression " +
                                              std::to_string(std::get<3>(run)));
    }
}

// Hand-derived counts from workloads/tests/README.md (Dual variant), made from
// the specification before the model had the lazy merge or the pool.
void dual_variant_trace_replay() {
    const auto small_l = merge_on(config_file("dual-small-l"));
    auto one_line_accel = small_l;
    one_line_accel.accel_cache_lines = one_line_accel.cache_ways = 1;
    auto forward = small_l;
    forward.dirty_transfer = DirtyTransfer::Forward;
    auto permission = one_line_accel;
    permission.upgrade_grant = UpgradeGrant::Permission;
    auto small_cpu = small_l;
    small_cpu.cpu_cache_lines = small_cpu.cache_ways = 2;
    auto one_region = small_l;
    one_region.directory_region_entries = one_region.directory_region_ways = 1;
    auto silent = merge_on(config_file("dual-silent"));
    silent.directory_line_entries = silent.directory_line_ways = 1;
    auto revoked = one_region;
    revoked.owner_bypass_entries = revoked.owner_bypass_ways = 4;
    const auto pool8 = with_pool(config_file("dual-default"), 8, 8);
    const auto pool4 = with_pool(config_file("dual-default"), 4, 4);
    auto pool4_plru = pool4;
    pool4_plru.replacement = Replacement::TreePlru;
    const auto sets = with_pool(config_file("dual-default"), 8, 2);
    auto sets_plru = sets;
    sets_plru.replacement = Replacement::TreePlru;
    auto pool_bypass = pool4;
    pool_bypass.owner_bypass_entries = pool_bypass.owner_bypass_ways = 4;

    const Counts modified{{"read_ops", 3}, {"write_ops", 4}, {"cache_data_misses", 6}, {"cache_permission_misses", 1},
        {"directory_demand_lookups", 7}, {"memory_line_reads", 7}, {"memory_line_writes", 3}, {"downgraded_lines", 3},
        {"dirty_writeback_lines.coherence", 3}, {"invalidated_lines.coherence", 1},
        {"invalidated_lines.split_replacement", 2}, {"split_line_allocations", 3}, {"split_owner_transfers", 3},
        {"line_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 2},
        {"data_miss_causes.cold", 5}, {"data_miss_causes.coherence", 1}, {"permission_miss_causes.coherence", 1},
        {"owner_region_lookups", 1}, {"dual_variant.line_entry_merges", 1}};
    const Counts modified_messages{{"GetS", 3}, {"GetM", 4}, {"GrantS", 3}, {"GrantM", 4}, {"ProbeS", 3},
        {"ProbeI", 3}, {"ProbeData", 3}, {"ProbeDone", 6}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 7},
        {"MemWrite", 3}, {"MemData", 7}, {"MemAck", 3}, {"total.coherence", 59}, {"total.split_replacement", 4}};
    const Counts written{{"read_ops", 4}, {"write_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 6},
        {"cache_permission_misses", 1}, {"directory_demand_lookups", 7}, {"directory_release_lookups", 2},
        {"memory_line_reads", 7}, {"memory_line_writes", 3}, {"downgraded_lines", 3},
        {"dirty_writeback_lines.coherence", 3}, {"invalidated_lines.cache_replacement", 2},
        {"invalidated_lines.split_replacement", 1}, {"split_line_allocations", 3}, {"split_owner_transfers", 3},
        {"line_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 2},
        {"data_miss_causes.cold", 5}, {"data_miss_causes.cache_replacement", 1},
        {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 2}, {"bypass_eligible_lookups", 1},
        {"dual_variant.line_entry_merges", 1}, {"dual_variant.unmerged_single_sharer_victims", 1},
        {"dual_variant.merged_line_upgrades", 1}};
    const Counts written_messages{{"GetS", 3}, {"GetM", 4}, {"PutS", 2}, {"GrantS", 3}, {"GrantM", 4},
        {"ReleaseAck", 2}, {"ProbeS", 3}, {"ProbeI", 1}, {"ProbeData", 3}, {"ProbeDone", 4}, {"Commit", 7},
        {"CommitAck", 7}, {"MemRead", 7}, {"MemWrite", 3}, {"MemData", 7}, {"MemAck", 3}, {"total.coherence", 57},
        {"total.cache_replacement", 4}, {"total.split_replacement", 2}};
    const Counts skip{{"read_ops", 8}, {"cache_data_misses", 8}, {"directory_demand_lookups", 8},
        {"memory_line_reads", 8}, {"downgraded_lines", 1}, {"invalidated_lines.split_replacement", 3},
        {"split_line_allocations", 3}, {"split_owner_transfers", 1}, {"line_directory_evictions", 1},
        {"region_directory_evictions", 1}, {"peak_line_entries_live", 2}, {"peak_region_entries_live", 3},
        {"data_miss_causes.cold", 8}, {"owner_region_lookups", 1}, {"dual_variant.pool_peak_entries_live", 4},
        {"dual_variant.region_entries_evicted_by_splits", 1}};
    const Counts skip_messages{{"GetS", 8}, {"GrantS", 4}, {"GrantM", 4}, {"ProbeS", 1}, {"ProbeI", 3},
        {"ProbeDone", 4}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemData", 8}, {"total.coherence", 50},
        {"total.split_replacement", 6}};
    const Links skip_links{{"cache_to_directory", {20, 200, 0, 200}}, {"directory_to_cache", {20, 200, 512, 712}},
                           {"directory_to_memory", {8, 80, 0, 80}}, {"memory_to_directory", {8, 80, 512, 592}}};
    const std::vector<HandCount> cases{
        {"dual-variant-merge-shared", "dual-small-l, 1-line accel", one_line_accel,
         {{"read_ops", 3}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 5},
          {"directory_demand_lookups", 5}, {"directory_release_lookups", 1}, {"memory_line_reads", 5},
          {"memory_line_writes", 2}, {"downgraded_lines", 2}, {"dirty_writeback_lines.coherence", 2},
          {"invalidated_lines.cache_replacement", 1}, {"split_line_allocations", 2}, {"split_owner_transfers", 2},
          {"line_directory_evictions", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 2},
          {"data_miss_causes.cold", 5}, {"owner_region_lookups", 1}, {"dual_variant.line_entry_merges", 1}},
         {{"GetS", 2}, {"GetM", 3}, {"PutS", 1}, {"GrantS", 2}, {"GrantM", 3}, {"ReleaseAck", 1}, {"ProbeS", 2},
          {"ProbeData", 2}, {"ProbeDone", 2}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemWrite", 2},
          {"MemData", 5}, {"MemAck", 2}, {"total.coherence", 40}, {"total.cache_replacement", 2}},
         {{"cache_to_directory", {15, 150, 128, 278}}, {"directory_to_cache", {13, 130, 320, 450}},
          {"directory_to_memory", {7, 70, 128, 198}}, {"memory_to_directory", {7, 70, 320, 390}}}},
        {"dual-variant-merged-s-probe", "dual-small-l, 1-line accel", one_line_accel,
         {{"read_ops", 4}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 6},
          {"directory_demand_lookups", 6}, {"directory_release_lookups", 2}, {"memory_line_reads", 6},
          {"memory_line_writes", 2}, {"downgraded_lines", 2}, {"dirty_writeback_lines.coherence", 2},
          {"invalidated_lines.cache_replacement", 2}, {"invalidated_lines.split_replacement", 1},
          {"split_line_allocations", 3}, {"split_owner_transfers", 3}, {"line_directory_evictions", 2},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 2}, {"data_miss_causes.cold", 5},
          {"data_miss_causes.cache_replacement", 1}, {"owner_region_lookups", 1},
          {"dual_variant.line_entry_merges", 1}, {"dual_variant.unmerged_single_sharer_victims", 1}},
         {{"GetS", 3}, {"GetM", 3}, {"PutS", 2}, {"GrantS", 3}, {"GrantM", 3}, {"ReleaseAck", 2}, {"ProbeS", 3},
          {"ProbeI", 1}, {"ProbeData", 2}, {"ProbeDone", 4}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6},
          {"MemWrite", 2}, {"MemData", 6}, {"MemAck", 2}, {"total.coherence", 48}, {"total.cache_replacement", 4},
          {"total.split_replacement", 2}},
         {{"cache_to_directory", {20, 200, 128, 328}}, {"directory_to_cache", {18, 180, 384, 564}},
          {"directory_to_memory", {8, 80, 128, 208}}, {"memory_to_directory", {8, 80, 384, 464}}}},
        {"dual-variant-merge-modified", "dual-small-l", small_l, modified, modified_messages,
         {{"cache_to_directory", {23, 230, 192, 422}}, {"directory_to_cache", {20, 200, 448, 648}},
          {"directory_to_memory", {10, 100, 192, 292}}, {"memory_to_directory", {10, 100, 448, 548}}}},
        {"dual-variant-merge-modified", "dual-small-l, forward", forward,
         with(modified, {{"memory_line_reads", 4}, {"forwarded_lines", 3}}),
         with(modified_messages, {{"GrantS", 0}, {"MemRead", 4}, {"MemData", 4}, {"FwdData", 3},
                                  {"total.coherence", 53}}),
         {{"cache_to_directory", {23, 230, 192, 422}}, {"directory_to_cache", {17, 170, 256, 426}},
          {"cache_to_cache", {3, 30, 192, 222}}, {"directory_to_memory", {7, 70, 192, 262}},
          {"memory_to_directory", {7, 70, 256, 326}}}},
        {"dual-variant-merged-write", "dual-small-l, 1-line accel", one_line_accel, written, written_messages,
         {{"cache_to_directory", {23, 230, 192, 422}}, {"directory_to_cache", {20, 200, 448, 648}},
          {"directory_to_memory", {10, 100, 192, 292}}, {"memory_to_directory", {10, 100, 448, 548}}}},
        {"dual-variant-merged-write", "dual-small-l, 1-line accel, permission", permission,
         with(written, {{"memory_line_reads", 6}, {"permission_only_grants", 1}}),
         with(written_messages, {{"GetM", 3}, {"Upgrade", 1}, {"MemRead", 6}, {"MemData", 6},
                                 {"total.coherence", 55}}),
         {{"cache_to_directory", {23, 230, 192, 422}}, {"directory_to_cache", {20, 200, 384, 584}},
          {"directory_to_memory", {9, 90, 192, 282}}, {"memory_to_directory", {9, 90, 384, 474}}}},
        {"dual-variant-no-merge", "dual-small-l", small_l,
         {{"read_ops", 4}, {"write_ops", 7}, {"cache_data_misses", 11}, {"directory_demand_lookups", 11},
          {"memory_line_reads", 11}, {"memory_line_writes", 6}, {"downgraded_lines", 2},
          {"invalidated_lines.coherence", 2}, {"invalidated_lines.split_replacement", 6},
          {"dirty_writeback_lines.coherence", 4}, {"dirty_writeback_lines.split_replacement", 2},
          {"split_line_allocations", 5}, {"split_owner_transfers", 4}, {"line_directory_evictions", 4},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 2}, {"data_miss_causes.cold", 9},
          {"data_miss_causes.coherence", 1}, {"data_miss_causes.split_replacement", 1}, {"owner_region_lookups", 1},
          {"dual_variant.unmerged_single_sharer_victims", 2}},
         {{"GetS", 4}, {"GetM", 7}, {"GrantS", 3}, {"GrantM", 8}, {"ProbeS", 2}, {"ProbeI", 8}, {"ProbeData", 6},
          {"ProbeDone", 10}, {"Commit", 11}, {"CommitAck", 11}, {"MemRead", 11}, {"MemWrite", 6}, {"MemData", 11},
          {"MemAck", 6}, {"total.coherence", 86}, {"total.split_replacement", 18}, {"ProbeI.split_replacement", 6},
          {"ProbeData.split_replacement", 2}, {"ProbeDone.split_replacement", 6}, {"MemWrite.split_replacement", 2},
          {"MemAck.split_replacement", 2}},
         {{"cache_to_directory", {38, 380, 384, 764}}, {"directory_to_cache", {32, 320, 704, 1024}},
          {"directory_to_memory", {17, 170, 384, 554}}, {"memory_to_directory", {17, 170, 704, 874}}}},
        {"dual-variant-merge-same-region", "dual-small-l", small_l,
         {{"read_ops", 5}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 6},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 7}, {"memory_line_reads", 7},
          {"memory_line_writes", 3}, {"downgraded_lines", 3}, {"dirty_writeback_lines.coherence", 3},
          {"invalidated_lines.coherence", 1}, {"invalidated_lines.split_replacement", 2},
          {"split_line_allocations", 3}, {"split_owner_transfers", 3}, {"line_directory_evictions", 2},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 5},
          {"data_miss_causes.coherence", 1}, {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 2},
          {"dual_variant.line_entry_merges", 1}},
         {{"GetS", 4}, {"GetM", 3}, {"GrantS", 3}, {"GrantM", 4}, {"ProbeS", 3}, {"ProbeI", 3}, {"ProbeData", 3},
          {"ProbeDone", 6}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 7}, {"MemWrite", 3}, {"MemData", 7},
          {"MemAck", 3}, {"total.coherence", 59}, {"total.split_replacement", 4}},
         {{"cache_to_directory", {23, 230, 192, 422}}, {"directory_to_cache", {20, 200, 448, 648}},
          {"directory_to_memory", {10, 100, 192, 292}}, {"memory_to_directory", {10, 100, 448, 548}}}},
        {"dual-variant-merged-release", "dual-small-l, 2-line CPU cache", small_cpu,
         {{"read_ops", 5}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 6},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 7}, {"directory_release_lookups", 1},
          {"memory_line_reads", 7}, {"memory_line_writes", 3}, {"downgraded_lines", 2},
          {"invalidated_lines.coherence", 1}, {"invalidated_lines.cache_replacement", 1},
          {"dirty_writeback_lines.coherence", 2}, {"dirty_writeback_lines.cache_replacement", 1},
          {"split_line_allocations", 2}, {"split_owner_transfers", 2}, {"line_directory_evictions", 1},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 2}, {"data_miss_causes.cold", 5},
          {"data_miss_causes.coherence", 1}, {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 1},
          {"dual_variant.line_entry_merges", 1}},
         {{"GetS", 4}, {"GetM", 3}, {"PutM", 1}, {"GrantS", 2}, {"GrantM", 5}, {"ReleaseAck", 1}, {"ProbeS", 2},
          {"ProbeI", 1}, {"ProbeData", 2}, {"ProbeDone", 3}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 7},
          {"MemWrite", 3}, {"MemData", 7}, {"MemAck", 3}, {"total.coherence", 54}, {"total.cache_replacement", 4}},
         {{"cache_to_directory", {20, 200, 192, 392}}, {"directory_to_cache", {18, 180, 448, 628}},
          {"directory_to_memory", {10, 100, 192, 292}}, {"memory_to_directory", {10, 100, 448, 548}}}},
        {"dual-variant-merged-replace", "dual-small-l, 1 region slot", one_region,
         {{"read_ops", 6}, {"write_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 8},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 9}, {"memory_line_reads", 9},
          {"memory_line_writes", 4}, {"downgraded_lines", 2}, {"invalidated_lines.coherence", 1},
          {"invalidated_lines.directory_replacement", 3}, {"dirty_writeback_lines.coherence", 2},
          {"dirty_writeback_lines.directory_replacement", 2}, {"split_line_allocations", 2},
          {"split_owner_transfers", 2}, {"line_directory_evictions", 1}, {"region_directory_evictions", 2},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 6},
          {"data_miss_causes.directory_replacement", 2}, {"permission_miss_causes.coherence", 1},
          {"owner_region_lookups", 3}, {"dual_variant.line_entry_merges", 1}},
         {{"GetS", 5}, {"GetM", 4}, {"GrantS", 2}, {"GrantM", 7}, {"ProbeS", 2}, {"ProbeI", 4}, {"ProbeData", 4},
          {"ProbeDone", 6}, {"Commit", 9}, {"CommitAck", 9}, {"MemRead", 9}, {"MemWrite", 4}, {"MemData", 9},
          {"MemAck", 4}, {"total.coherence", 66}, {"total.directory_replacement", 12},
          {"ProbeI.directory_replacement", 3}, {"ProbeData.directory_replacement", 2},
          {"ProbeDone.directory_replacement", 3}, {"MemWrite.directory_replacement", 2},
          {"MemAck.directory_replacement", 2}},
         {{"cache_to_directory", {28, 280, 256, 536}}, {"directory_to_cache", {24, 240, 576, 816}},
          {"directory_to_memory", {13, 130, 256, 386}}, {"memory_to_directory", {13, 130, 576, 706}}}},
        {"dual-variant-merge-silent", "dual-silent, 1 line slot", silent,
         {{"read_ops", 7}, {"write_ops", 1}, {"cache_data_misses", 8}, {"directory_demand_lookups", 8},
          {"directory_release_lookups", 1}, {"memory_line_reads", 8}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"silent_evictions", 3}, {"invalidated_lines.cache_replacement", 4},
          {"invalidated_lines.split_replacement", 2}, {"dirty_writeback_lines.cache_replacement", 1},
          {"split_line_allocations", 3}, {"split_owner_transfers", 2}, {"empty_probe_targets", 1},
          {"line_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4},
          {"data_miss_causes.cold", 8}, {"dual_variant.line_entry_merges", 1}},
         {{"GetS", 7}, {"GetM", 1}, {"PutM", 1}, {"GrantS", 3}, {"GrantM", 5}, {"ReleaseAck", 1}, {"ProbeS", 2},
          {"ProbeI", 2}, {"ProbeDone", 4}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemWrite", 1},
          {"MemData", 8}, {"MemAck", 1}, {"total.coherence", 52}, {"total.cache_replacement", 4},
          {"total.split_replacement", 4}},
         {{"cache_to_directory", {21, 210, 64, 274}}, {"directory_to_cache", {21, 210, 512, 722}},
          {"directory_to_memory", {9, 90, 64, 154}}, {"memory_to_directory", {9, 90, 512, 602}}}},
        {"dual-variant-merge-revoked", "dual-small-l, bypass, 1 region slot", revoked,
         {{"read_ops", 6}, {"write_ops", 2}, {"cache_data_misses", 7}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 7}, {"memory_line_reads", 8}, {"memory_line_writes", 2},
          {"downgraded_lines", 2}, {"invalidated_lines.coherence", 1}, {"invalidated_lines.directory_replacement", 3},
          {"dirty_writeback_lines.coherence", 1}, {"dirty_writeback_lines.directory_replacement", 1},
          {"split_line_allocations", 2}, {"split_owner_transfers", 1}, {"line_directory_evictions", 1},
          {"region_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1},
          {"data_miss_causes.cold", 6}, {"data_miss_causes.directory_replacement", 1},
          {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 1}, {"dual_variant.line_entry_merges", 1},
          {"bypass.bypassed_misses", 1}, {"bypass.bypass_grants", 2}, {"bypass.bypass_grants_refused", 1},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_revocations.region_replacement", 1},
          {"bypass.bypass_stale_probes", 1}, {"bypass.bypass_sweep_probes", 2}},
         {{"GetS", 6}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 5}, {"ProbeS", 2}, {"ProbeI", 3}, {"ProbeData", 2},
          {"ProbeDone", 5}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 8}, {"MemWrite", 2}, {"MemData", 8},
          {"MemAck", 2}, {"total.coherence", 53}, {"total.directory_replacement", 7}},
         {{"cache_to_directory", {21, 210, 128, 338}}, {"directory_to_cache", {19, 190, 448, 638}},
          {"directory_to_memory", {10, 100, 128, 228}}, {"memory_to_directory", {10, 100, 512, 612}}}},
        {"dual-variant-pool-regions", "dual-default, 8-slot pool", pool8,
         {{"read_ops", 9}, {"cache_read_hits", 1}, {"cache_data_misses", 8}, {"directory_demand_lookups", 8},
          {"memory_line_reads", 8}, {"peak_region_entries_live", 8}, {"data_miss_causes.cold", 8},
          {"dual_variant.pool_peak_entries_live", 8}},
         {{"GetS", 8}, {"GrantM", 8}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemData", 8},
          {"total.coherence", 48}},
         {{"cache_to_directory", {16, 160, 0, 160}}, {"directory_to_cache", {16, 160, 512, 672}},
          {"directory_to_memory", {8, 80, 0, 80}}, {"memory_to_directory", {8, 80, 512, 592}}}},
        {"dual-variant-pool-lines", "dual-default, 8-slot pool", pool8,
         {{"read_ops", 6}, {"write_ops", 6}, {"cache_data_misses", 12}, {"directory_demand_lookups", 12},
          {"memory_line_reads", 12}, {"memory_line_writes", 6}, {"downgraded_lines", 6},
          {"dirty_writeback_lines.coherence", 6}, {"split_line_allocations", 6}, {"split_owner_transfers", 6},
          {"peak_line_entries_live", 6}, {"peak_region_entries_live", 3}, {"data_miss_causes.cold", 12},
          {"owner_region_lookups", 3}, {"dual_variant.pool_peak_entries_live", 6}},
         {{"GetS", 6}, {"GetM", 6}, {"GrantS", 6}, {"GrantM", 6}, {"ProbeS", 6}, {"ProbeData", 6}, {"ProbeDone", 6},
          {"Commit", 12}, {"CommitAck", 12}, {"MemRead", 12}, {"MemWrite", 6}, {"MemData", 12}, {"MemAck", 6},
          {"total.coherence", 102}},
         {{"cache_to_directory", {36, 360, 384, 744}}, {"directory_to_cache", {30, 300, 768, 1068}},
          {"directory_to_memory", {18, 180, 384, 564}}, {"memory_to_directory", {18, 180, 768, 948}}}},
        {"dual-variant-pool-skip", "dual-default, 4-slot pool", pool4, skip, skip_messages, skip_links},
        {"dual-variant-pool-skip", "dual-default, 4-slot pool, tree_plru", pool4_plru,
         with(skip, {{"invalidated_lines.split_replacement", 1}, {"invalidated_lines.directory_replacement", 2},
                     {"split_line_allocations", 2}, {"dual_variant.line_entries_evicted_by_region_allocations", 1}}),
         with(skip_messages, {{"GrantS", 3}, {"GrantM", 5}, {"total.split_replacement", 2},
                              {"total.directory_replacement", 4}}),
         skip_links},
        {"dual-variant-pool-cross-type", "dual-default, 4-slot pool", pool4,
         {{"read_ops", 8}, {"write_ops", 2}, {"cache_data_misses", 10}, {"directory_demand_lookups", 10},
          {"memory_line_reads", 10}, {"memory_line_writes", 2}, {"downgraded_lines", 1},
          {"invalidated_lines.directory_replacement", 5}, {"invalidated_lines.split_replacement", 1},
          {"dirty_writeback_lines.directory_replacement", 2}, {"split_line_allocations", 2},
          {"split_owner_transfers", 1}, {"line_directory_evictions", 1}, {"region_directory_evictions", 3},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4}, {"data_miss_causes.cold", 8},
          {"data_miss_causes.directory_replacement", 1}, {"data_miss_causes.split_replacement", 1},
          {"owner_region_lookups", 1}, {"dual_variant.pool_peak_entries_live", 4},
          {"dual_variant.region_entries_evicted_by_splits", 1},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}},
         {{"GetS", 8}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 8}, {"ProbeS", 1}, {"ProbeI", 6}, {"ProbeData", 2},
          {"ProbeDone", 7}, {"Commit", 10}, {"CommitAck", 10}, {"MemRead", 10}, {"MemWrite", 2}, {"MemData", 10},
          {"MemAck", 2}, {"total.coherence", 62}, {"total.directory_replacement", 16}, {"total.split_replacement", 2}},
         {{"cache_to_directory", {29, 290, 128, 418}}, {"directory_to_cache", {27, 270, 640, 910}},
          {"directory_to_memory", {12, 120, 128, 248}}, {"memory_to_directory", {12, 120, 640, 760}}}},
        {"dual-variant-pool-own-region-requester", "dual-default, 4-slot pool", pool4,
         {{"read_ops", 8}, {"write_ops", 2}, {"cache_data_misses", 10}, {"directory_demand_lookups", 10},
          {"memory_line_reads", 10}, {"memory_line_writes", 2}, {"downgraded_lines", 1},
          {"invalidated_lines.directory_replacement", 3}, {"invalidated_lines.split_replacement", 2},
          {"dirty_writeback_lines.split_replacement", 2}, {"split_line_allocations", 2},
          {"split_owner_transfers", 1}, {"line_directory_evictions", 1}, {"region_directory_evictions", 2},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4}, {"data_miss_causes.cold", 7},
          {"data_miss_causes.directory_replacement", 2}, {"data_miss_causes.split_replacement", 1},
          {"owner_region_lookups", 1}, {"dual_variant.pool_peak_entries_live", 4},
          {"dual_variant.region_entries_evicted_by_splits", 1},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}},
         {{"GetS", 8}, {"GetM", 2}, {"GrantS", 3}, {"GrantM", 7}, {"ProbeS", 1}, {"ProbeI", 5}, {"ProbeData", 2},
          {"ProbeDone", 6}, {"Commit", 10}, {"CommitAck", 10}, {"MemRead", 10}, {"MemWrite", 2}, {"MemData", 10},
          {"MemAck", 2}, {"total.coherence", 62}, {"total.directory_replacement", 6}, {"total.split_replacement", 10}},
         {{"cache_to_directory", {28, 280, 128, 408}}, {"directory_to_cache", {26, 260, 640, 900}},
          {"directory_to_memory", {12, 120, 128, 248}}, {"memory_to_directory", {12, 120, 640, 760}}}},
        {"dual-variant-pool-own-region-dirty", "dual-default, 4-slot pool", pool4,
         {{"read_ops", 8}, {"write_ops", 2}, {"cache_data_misses", 9}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 10}, {"memory_line_reads", 10}, {"memory_line_writes", 2},
          {"downgraded_lines", 2}, {"invalidated_lines.coherence", 1},
          {"invalidated_lines.directory_replacement", 2}, {"invalidated_lines.split_replacement", 1},
          {"dirty_writeback_lines.directory_replacement", 1}, {"dirty_writeback_lines.split_replacement", 1},
          {"split_line_allocations", 2}, {"split_owner_transfers", 2}, {"line_directory_evictions", 1},
          {"region_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4},
          {"data_miss_causes.cold", 6}, {"data_miss_causes.coherence", 1},
          {"data_miss_causes.directory_replacement", 1}, {"data_miss_causes.split_replacement", 1},
          {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 1},
          {"dual_variant.pool_peak_entries_live", 4}, {"dual_variant.region_entries_evicted_by_splits", 1},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}},
         {{"GetS", 8}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 8}, {"ProbeS", 2}, {"ProbeI", 4}, {"ProbeData", 2},
          {"ProbeDone", 6}, {"Commit", 10}, {"CommitAck", 10}, {"MemRead", 10}, {"MemWrite", 2}, {"MemData", 10},
          {"MemAck", 2}, {"total.coherence", 66}, {"total.directory_replacement", 7}, {"total.split_replacement", 5}},
         {{"cache_to_directory", {28, 280, 128, 408}}, {"directory_to_cache", {26, 260, 640, 900}},
          {"directory_to_memory", {12, 120, 128, 248}}, {"memory_to_directory", {12, 120, 640, 760}}}},
        {"dual-variant-pool-sets", "dual-default, 8-slot 2-way pool", sets,
         {{"read_ops", 7}, {"write_ops", 5}, {"cache_data_misses", 11}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 12}, {"memory_line_reads", 12}, {"memory_line_writes", 5},
          {"downgraded_lines", 5}, {"dirty_writeback_lines.coherence", 5}, {"invalidated_lines.coherence", 1},
          {"split_line_allocations", 4}, {"split_owner_transfers", 4}, {"peak_line_entries_live", 4},
          {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 10}, {"data_miss_causes.coherence", 1},
          {"permission_miss_causes.shared_grant", 1}, {"owner_region_lookups", 4},
          {"dual_variant.pool_peak_entries_live", 5}},
         {{"GetS", 7}, {"GetM", 5}, {"GrantS", 5}, {"GrantM", 7}, {"ProbeS", 5}, {"ProbeI", 1}, {"ProbeData", 5},
          {"ProbeDone", 6}, {"Commit", 12}, {"CommitAck", 12}, {"MemRead", 12}, {"MemWrite", 5}, {"MemData", 12},
          {"MemAck", 5}, {"total.coherence", 99}},
         {{"cache_to_directory", {35, 350, 320, 670}}, {"directory_to_cache", {30, 300, 768, 1068}},
          {"directory_to_memory", {17, 170, 320, 490}}, {"memory_to_directory", {17, 170, 768, 938}}}},
        {"dual-variant-pool-sets-plru", "dual-default, 8-slot 2-way pool, tree_plru", sets_plru,
         {{"read_ops", 3}, {"write_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 5},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
          {"memory_line_writes", 3}, {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1},
          {"invalidated_lines.coherence", 1}, {"invalidated_lines.directory_replacement", 2},
          {"dirty_writeback_lines.directory_replacement", 2}, {"split_line_allocations", 1},
          {"split_owner_transfers", 1}, {"region_directory_evictions", 1}, {"peak_line_entries_live", 1},
          {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 5}, {"permission_miss_causes.coherence", 1},
          {"owner_region_lookups", 2}, {"dual_variant.pool_peak_entries_live", 2}},
         {{"GetS", 2}, {"GetM", 4}, {"GrantS", 1}, {"GrantM", 5}, {"ProbeS", 1}, {"ProbeI", 3}, {"ProbeData", 3},
          {"ProbeDone", 4}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemWrite", 3}, {"MemData", 6},
          {"MemAck", 3}, {"total.coherence", 43}, {"total.directory_replacement", 10}},
         {{"cache_to_directory", {19, 190, 192, 382}}, {"directory_to_cache", {16, 160, 384, 544}},
          {"directory_to_memory", {9, 90, 192, 282}}, {"memory_to_directory", {9, 90, 384, 474}}}},
        {"dual-variant-pool-merge", "dual-default, 4-slot pool, merge", merge_on(pool4),
         {{"read_ops", 3}, {"write_ops", 5}, {"cache_read_hits", 1}, {"cache_data_misses", 6},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 7}, {"memory_line_reads", 7},
          {"memory_line_writes", 1}, {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1},
          {"invalidated_lines.coherence", 1}, {"split_line_allocations", 1}, {"split_owner_transfers", 1},
          {"line_directory_evictions", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4},
          {"data_miss_causes.cold", 6}, {"permission_miss_causes.coherence", 1}, {"dual_variant.line_entry_merges", 1},
          {"dual_variant.pool_peak_entries_live", 4}, {"dual_variant.line_entries_evicted_by_region_allocations", 1}},
         {{"GetS", 2}, {"GetM", 5}, {"GrantS", 1}, {"GrantM", 6}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeData", 1},
          {"ProbeDone", 2}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 7}, {"MemWrite", 1}, {"MemData", 7},
          {"MemAck", 1}, {"total.coherence", 49}},
         {{"cache_to_directory", {17, 170, 64, 234}}, {"directory_to_cache", {16, 160, 448, 608}},
          {"directory_to_memory", {8, 80, 64, 144}}, {"memory_to_directory", {8, 80, 448, 528}}}},
        {"dual-variant-pool-merge-unpublished", "dual-default, 4-slot pool, merge", merge_on(pool4),
         {{"read_ops", 4}, {"write_ops", 4}, {"cache_data_misses", 7}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 8}, {"memory_line_reads", 8}, {"memory_line_writes", 2},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1},
          {"dirty_writeback_lines.directory_replacement", 1}, {"invalidated_lines.coherence", 1},
          {"invalidated_lines.directory_replacement", 1}, {"split_line_allocations", 1}, {"split_owner_transfers", 1},
          {"line_directory_evictions", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4},
          {"data_miss_causes.cold", 6}, {"data_miss_causes.directory_replacement", 1},
          {"permission_miss_causes.coherence", 1}, {"owner_region_lookups", 1},
          {"dual_variant.unmerged_single_sharer_victims", 1}, {"dual_variant.pool_peak_entries_live", 4},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}},
         {{"GetS", 4}, {"GetM", 4}, {"GrantS", 1}, {"GrantM", 7}, {"ProbeS", 1}, {"ProbeI", 2}, {"ProbeData", 2},
          {"ProbeDone", 3}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemWrite", 2}, {"MemData", 8},
          {"MemAck", 2}, {"total.coherence", 55}, {"total.directory_replacement", 5}},
         {{"cache_to_directory", {21, 210, 128, 338}}, {"directory_to_cache", {19, 190, 512, 702}},
          {"directory_to_memory", {10, 100, 128, 228}}, {"memory_to_directory", {10, 100, 512, 612}}}},
        {"dual-variant-pool-bypass-split", "dual-default, 4-slot pool, bypass", pool_bypass,
         {{"read_ops", 6}, {"write_ops", 1}, {"cache_data_misses", 7}, {"directory_demand_lookups", 6},
          {"memory_line_reads", 7}, {"memory_line_writes", 1}, {"invalidated_lines.split_replacement", 2},
          {"invalidated_lines.directory_replacement", 1}, {"dirty_writeback_lines.split_replacement", 1},
          {"split_line_allocations", 1}, {"empty_probe_targets", 1}, {"region_directory_evictions", 2},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4}, {"data_miss_causes.cold", 6},
          {"data_miss_causes.split_replacement", 1}, {"dual_variant.pool_peak_entries_live", 4},
          {"dual_variant.region_entries_evicted_by_splits", 1}, {"bypass.bypassed_misses", 1},
          {"bypass.bypass_grants", 5}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_revocations.region_replacement", 2}, {"bypass.bypass_stale_probes", 1},
          {"bypass.bypass_sweep_probes", 2}},
         {{"GetS", 6}, {"GrantS", 1}, {"GrantM", 5}, {"ProbeS", 1}, {"ProbeI", 2}, {"ProbeData", 1}, {"ProbeDone", 3},
          {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 7}, {"MemWrite", 1}, {"MemData", 7}, {"MemAck", 1},
          {"total.coherence", 40}, {"total.split_replacement", 5}, {"total.directory_replacement", 2}},
         {{"cache_to_directory", {16, 160, 64, 224}}, {"directory_to_cache", {15, 150, 384, 534}},
          {"directory_to_memory", {8, 80, 64, 144}}, {"memory_to_directory", {8, 80, 448, 528}}}},
        {"dual-variant-pool-bypass-grant", "dual-default, 4-slot pool, bypass", pool_bypass,
         {{"read_ops", 8}, {"write_ops", 1}, {"cache_data_misses", 9}, {"directory_demand_lookups", 6},
          {"memory_line_reads", 9}, {"memory_line_writes", 1}, {"downgraded_lines", 1},
          {"invalidated_lines.directory_replacement", 3}, {"dirty_writeback_lines.directory_replacement", 1},
          {"split_line_allocations", 1}, {"line_directory_evictions", 1}, {"region_directory_evictions", 1},
          {"peak_line_entries_live", 1}, {"peak_region_entries_live", 4}, {"data_miss_causes.cold", 8},
          {"data_miss_causes.directory_replacement", 1}, {"dual_variant.pool_peak_entries_live", 4},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}, {"bypass.bypassed_misses", 3},
          {"bypass.bypass_grants", 5}, {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 1},
          {"bypass.bypass_sweep_probes", 1}},
         {{"GetS", 5}, {"GetM", 1}, {"GrantS", 1}, {"GrantM", 5}, {"ProbeS", 1}, {"ProbeI", 3}, {"ProbeData", 1},
          {"ProbeDone", 4}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 9}, {"MemWrite", 1}, {"MemData", 9},
          {"MemAck", 1}, {"total.coherence", 44}, {"total.directory_replacement", 9}},
         {{"cache_to_directory", {17, 170, 64, 234}}, {"directory_to_cache", {16, 160, 384, 544}},
          {"directory_to_memory", {10, 100, 64, 164}}, {"memory_to_directory", {10, 100, 576, 676}}}},
        {"dual-variant-pool-bypass-refused", "dual-default, 4-slot pool, bypass", pool_bypass,
         {{"read_ops", 8}, {"write_ops", 1}, {"cache_data_misses", 9}, {"directory_demand_lookups", 7},
          {"memory_line_reads", 9}, {"memory_line_writes", 1}, {"downgraded_lines", 2},
          {"invalidated_lines.directory_replacement", 3}, {"dirty_writeback_lines.directory_replacement", 1},
          {"split_line_allocations", 2}, {"line_directory_evictions", 1}, {"region_directory_evictions", 1},
          {"peak_line_entries_live", 2}, {"peak_region_entries_live", 3}, {"data_miss_causes.cold", 8},
          {"data_miss_causes.directory_replacement", 1}, {"owner_region_lookups", 1},
          {"dual_variant.pool_peak_entries_live", 4}, {"dual_variant.line_entries_evicted_by_region_allocations", 1},
          {"bypass.bypassed_misses", 2}, {"bypass.bypass_grants", 3}, {"bypass.bypass_grants_refused", 1},
          {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 2}, {"bypass.bypass_sweep_probes", 1}},
         {{"GetS", 6}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 5}, {"ProbeS", 2}, {"ProbeI", 3}, {"ProbeData", 1},
          {"ProbeDone", 5}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 9}, {"MemWrite", 1}, {"MemData", 9},
          {"MemAck", 1}, {"total.coherence", 50}, {"total.directory_replacement", 9}},
         {{"cache_to_directory", {20, 200, 64, 264}}, {"directory_to_cache", {19, 190, 448, 638}},
          {"directory_to_memory", {10, 100, 64, 164}}, {"memory_to_directory", {10, 100, 576, 676}}}},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    auto mark_split = merge_on(with_pool(config_file("dual-small-l"), 8, 2));
    mark_split.line_bytes = 8;
    mark_split.cpu_cache_lines = 4;
    mark_split.accel_cache_lines = mark_split.cache_ways = 1;
    mark_split.directory_line_entries = mark_split.directory_line_ways = 4;
    mark_split.replacement = Replacement::TreePlru;
    mark_split.upgrade_grant = UpgradeGrant::Permission;
    mark_split.owner_bypass_entries = 8;
    mark_split.owner_bypass_ways = 4;
    compare_hand_count(
        {"dual-variant-merged-mark-split", "dual-small-l, 8-slot 2-way pool, merge, bypass", mark_split,
         {{"read_ops", 5}, {"write_ops", 3}, {"cache_data_misses", 8}, {"directory_demand_lookups", 8},
          {"directory_release_lookups", 4}, {"memory_line_reads", 8}, {"memory_line_writes", 2},
          {"downgraded_lines", 1}, {"invalidated_lines.cache_replacement", 4},
          {"invalidated_lines.split_replacement", 1}, {"dirty_writeback_lines.coherence", 1},
          {"dirty_writeback_lines.split_replacement", 1}, {"split_line_allocations", 5},
          {"split_owner_transfers", 3}, {"line_directory_evictions", 3}, {"region_directory_evictions", 1},
          {"peak_line_entries_live", 3}, {"peak_region_entries_live", 2}, {"empty_probe_targets", 4},
          {"data_miss_causes.cold", 6}, {"data_miss_causes.cache_replacement", 2},
          {"dual_variant.line_entry_merges", 2}, {"dual_variant.unmerged_single_sharer_victims", 1},
          {"dual_variant.pool_peak_entries_live", 4}, {"dual_variant.region_entries_evicted_by_splits", 1},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}, {"bypass.bypass_grants", 2},
          {"bypass.bypass_grants_refused", 1}, {"bypass.bypass_revocations.split", 2},
          {"bypass.bypass_stale_probes", 4}, {"bypass.bypass_sweep_probes", 1}},
         {{"GetS", 5}, {"GetM", 3}, {"PutS", 4}, {"ReleaseAck", 4}, {"GrantS", 5}, {"GrantM", 3}, {"ProbeS", 5},
          {"ProbeI", 2}, {"ProbeData", 2}, {"ProbeDone", 7}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8},
          {"MemData", 8}, {"MemWrite", 2}, {"MemAck", 2}},
         {}},
        mismatches);
    // The README's merge-off notes, only the counters they name.
    auto shared_off = one_line_accel, silent_off = silent, pool_off = pool4;
    shared_off.dual_merge = silent_off.dual_merge = pool_off.dual_merge = DualMerge::None;
    compare_listed("dual-variant-merge-shared", "merge off", shared_off,
                   {{"directory_demand_lookups", 6}, {"cache_read_hits", 0}, {"cache_data_misses", 6},
                    {"data_miss_causes.cold", 5}, {"data_miss_causes.split_replacement", 1}, {"memory_line_reads", 6},
                    {"owner_region_lookups", 2}, {"invalidated_lines.split_replacement", 1},
                    {"dual_variant.line_entry_merges", 0}},
                   mismatches);
    compare_listed("dual-variant-merge-silent", "merge off", silent_off,
                   {{"empty_probe_targets", 1}, {"split_line_allocations", 2}, {"dual_variant.line_entry_merges", 0}},
                   mismatches);
    compare_listed("dual-variant-pool-merge", "merge off", with_pool(config_file("dual-default"), 4, 4),
                   {{"invalidated_lines.directory_replacement", 1}, {"dirty_writeback_lines.directory_replacement", 1},
                    {"data_miss_causes.directory_replacement", 1}, {"dual_variant.line_entry_merges", 0}},
                   mismatches);
    {
        std::ifstream file("workloads/tests/dual-variant-merge-shared-v1.trace");
        const auto v = replay(shared_off, parse_trace(file, shared_off)).v4_counters;
        std::uint64_t total = 0;
        for (std::size_t op = 0; op < opcode_count; ++op) total += messages(v, static_cast<Opcode>(op));
        check(total == 50 && messages(v, Opcode::ProbeI) == 1 && messages(v, Opcode::ProbeDone) == 3 &&
                  messages(v, Opcode::GetS) == 3 && messages(v, Opcode::GrantM) == 4 &&
                  messages(v, Opcode::Commit) == 6 && messages(v, Opcode::MemRead) == 6,
              "dual-variant-merge-shared, merge off: messages differ from the README");
    }
    // Pool against two tables: these runs replace no entry, so each equals a
    // two-table run with room for everything but for the pool's peak.
    const std::vector<std::tuple<const char*, Config, Config>> equal{
        {"dual-variant-pool-regions", pool8,
         [] { auto c = config_file("dual-default"); c.directory_region_entries = c.directory_region_ways = 8; return c; }()},
        {"dual-variant-pool-lines", pool8, config_file("dual-default")},
        {"dual-variant-pool-sets", sets, config_file("dual-default")}};
    for (const auto& item : equal) {
        const auto trace = std::string("workloads/tests/") + std::get<0>(item) + "-v1.trace";
        check(lockstep(trace, std::get<1>(item), std::get<2>(item), trace + ", pool against two tables",
                       [](Counters&, Counters&) {}),
              trace + ": did not run");
    }
    check(mismatches.empty(), "hand values differ:\n" + mismatches);
    {
        // The result JSON's dual_variant object carries each counter under its
        // own name: the README's merge-shared counts, where only the merge is 1.
        std::ifstream file("workloads/tests/dual-variant-merge-shared-v1.trace");
        std::ostringstream out;
        write_result_json(out, one_line_accel, replay(one_line_accel, parse_trace(file, one_line_accel)));
        check(out.str().find("    \"dual_variant\": {\n"
                             "      \"line_entry_merges\": 1,\n"
                             "      \"unmerged_single_sharer_victims\": 0,\n"
                             "      \"merged_line_upgrades\": 0,\n"
                             "      \"pool_peak_entries_live\": 0,\n"
                             "      \"region_entries_evicted_by_splits\": 0,\n"
                             "      \"line_entries_evicted_by_region_allocations\": 0\n"
                             "    }\n") != std::string::npos,
              "dual-variant-merge-shared: result JSON dual_variant object");
    }
    merged_stale_owner();
    merged_stale_owner_regressions();
    pool_touch_order();
}

// Dual variant properties (docs/protocol.md, Variant invariants) on every test
// trace and the generated random traces (DGC_REPLAY_TEST_TRACES), on every dual
// config (2 and 4 agents, every option, small tables), bypass off and on (two
// tags in two ways), each with lazy merge, a 4-slot 2-way pool, and both with
// an 8-slot 4-way pool:
// - the invariants and the full scoreboard after every record, read data
//   equal to the run with the options off, and the misses equal to lookups
//   plus bypassed misses;
// - merge on against merge off: a merge run that replaces no line entry
//   equals the merge-off run after every record;
// - pool against two tables: with fully associative tables holding every unit
//   the trace touches, neither replaces an entry, and the runs are equal after
//   every record but for the pool's peak.
// Summed over the generated traces, every dual_variant counter is nonzero, and
// each equality runs more than 100 times.
void dual_variant_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    DualVariantCounters total;
    std::uint64_t passed = 0, merge_equal = 0, pool_equal = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : files("configs/dual", ".yml"))
            for (const std::uint64_t tags : {0, 2}) {
                std::ifstream config_file(config_path), trace_file(trace_path);
                auto off = parse_config(config_file);
                off.owner_bypass_entries = tags;
                off.owner_bypass_ways = tags == 0 ? 1 : tags;
                const auto context = trace_path + " on " + config_path + " with " + std::to_string(tags) + " tags";
                std::vector<TraceRecord> records;
                try {
                    records = parse_trace(trace_file, off);
                    replay(off, records);
                } catch (const std::exception&) {
                    continue; // Too many agents for the config, or a negative test.
                }
                const std::vector<std::pair<std::string, Config>> variants{
                    {"merge", merge_on(off)}, {"pool", with_pool(off, 4, 2)}, {"both", merge_on(with_pool(off, 8, 4))}};
                for (const auto& variant : variants) {
                    const auto& on = variant.second;
                    const auto at = context + ", " + variant.first;
                    CoherenceModel off_model(off), on_model(on);
                    ByteScoreboard board(on);
                    Metrics metrics(on);
                    for (const auto& record : records) {
                        const auto expected = off_model.apply(record, false);
                        StepResult result;
                        try {
                            result = on_model.apply(record, false);
                            board.observe(record, result, on_model.snapshot(), true);
                            metrics.observe(result);
                        } catch (const std::exception& e) {
                            throw std::runtime_error(at + ": " + e.what());
                        }
                        check(result.read_bytes == expected.read_bytes,
                              at + ": read bytes differ at seq " + std::to_string(record.seq));
                    }
                    const ReplayResult run{metrics.counters(), metrics.v4_counters(), records.size(),
                                           on_model.snapshot(), metrics.model_only_counters()};
                    check_traffic_totals(on, run, at);
                    const auto& c = run.counters;
                    check(c.cache_data_misses + c.cache_permission_misses ==
                              c.directory_demand_lookups + run.model_only_counters->bypass.bypassed_misses,
                          at + ": lookups plus bypassed misses");
                    ++passed;
                    if (variant.first == "merge" && c.line_directory_evictions == 0) {
                        check(lockstep(trace_path, off, on, at + " against merge off", [](Counters&, Counters&) {}),
                              at + ": merge equality did not run");
                        ++merge_equal;
                    }
                    if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                    const auto& v = run.model_only_counters->dual_variant;
                    total.line_entry_merges += v.line_entry_merges;
                    total.unmerged_single_sharer_victims += v.unmerged_single_sharer_victims;
                    total.merged_line_upgrades += v.merged_line_upgrades;
                    total.pool_peak_entries_live += v.pool_peak_entries_live;
                    total.region_entries_evicted_by_splits += v.region_entries_evicted_by_splits;
                    total.line_entries_evicted_by_region_allocations += v.line_entries_evicted_by_region_allocations;
                }
                // Room for every line and region the trace touches.
                std::set<std::uint64_t> lines, regions;
                for (const auto& record : records) {
                    lines.insert(record.address - record.address % off.line_bytes);
                    regions.insert(record.address - record.address % (off.line_bytes * off.region_lines));
                }
                auto two_tables = off;
                two_tables.directory_line_entries = two_tables.directory_line_ways = power_of_two_at_least(lines.size());
                two_tables.directory_region_entries = two_tables.directory_region_ways =
                    power_of_two_at_least(regions.size());
                const auto size = power_of_two_at_least(std::max<std::uint64_t>(2, lines.size() + regions.size()));
                const auto pool = with_pool(off, size, size);
                check(lockstep(trace_path, two_tables, pool, context + ", pool against two tables",
                               [](Counters&, Counters&) {}),
                      context + ": pool equality did not run");
                const auto counters = replay(pool, records).counters;
                check(counters.line_directory_evictions == 0 && counters.region_directory_evictions == 0,
                      context + ": the fully associative pool replaced an entry");
                ++pool_equal;
            }
    for (const auto& item : model_only_counter_values({{}, {}, 0, 0, {}, total}))
        if (item.first.compare(0, 13, "dual_variant.") == 0)
            check(item.second > 0, "never exercised by the generated traces: " + item.first);
    check(passed > 1000 && merge_equal > 100 && pool_equal > 100,
          "too few runs: " + std::to_string(passed) + " passed, " + std::to_string(merge_equal) +
              " merge equalities, " + std::to_string(pool_equal) + " pool equalities");
}

void miss_cause_sums() {
    std::vector<std::string> configs{"configs/default.yml"};
    for (const auto* mode : {"line", "region", "dual", "software"}) {
        const auto more = files(std::string("configs/") + mode, ".yml");
        configs.insert(configs.end(), more.begin(), more.end());
    }
    std::size_t passed = 0, skipped = 0;
    for (const auto& trace_path : files("workloads/tests", ".trace")) {
        for (const auto& config_path : configs) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            const auto config = parse_config(config_file);
            const std::string context = trace_path + " on " + config_path;
            ReplayResult result;
            try {
                result = replay(config, parse_trace(trace_file, config));
            } catch (const std::exception& e) {
                check(std::string(e.what()).find("metrics:") == std::string::npos, context + ": " + e.what());
                ++skipped;
                continue;
            }
            ++passed;
            const auto& c = result.counters;
            const auto& m = *result.model_only_counters;
            const auto& data = m.data_miss_causes;
            const auto& permission = m.permission_miss_causes;
            const auto data_sum = data.cold + data.cache_replacement + data.coherence + data.false_invalidation +
                                  data.directory_replacement + data.split_replacement + data.software;
            const auto permission_sum = permission.shared_grant + permission.coherence + permission.collateral_downgrade +
                                        permission.sharer_present + permission.region_sharer;
            const bool software = config.mode == Mode::Software;
            check(data_sum == c.cache_data_misses, context + ": data-miss causes");
            check(permission_sum == c.cache_permission_misses, context + ": permission-miss causes");
            check(software || data_sum + permission_sum == c.directory_demand_lookups + m.bypass.bypassed_misses,
                  context + ": lookups");
            // A removal or downgrade explains at most one later miss.
            check(data.coherence + data.false_invalidation <= c.invalidated_lines.coherence &&
                  data.false_invalidation <= c.false_invalidated_lines &&
                  data.cache_replacement <= c.invalidated_lines.cache_replacement &&
                  data.directory_replacement <= c.invalidated_lines.directory_replacement &&
                  data.split_replacement <= c.invalidated_lines.split_replacement &&
                  data.software <= result.v4_counters.invalidated_lines_software &&
                  permission.coherence + permission.collateral_downgrade <= c.downgraded_lines &&
                  permission.collateral_downgrade <= c.collateral_downgraded_lines,
                  context + ": more misses than removals");
            check(m.bypass_eligible_lookups <= c.directory_demand_lookups, context + ": bypass bound");
            if (config.mode == Mode::Line || software) check(m.bypass_eligible_lookups == 0, context + ": bypass");
            // A set dual presence bit is exact under notify, so the owner hits.
            if (config.mode == Mode::Dual && config.clean_eviction == CleanEviction::Notify)
                check(m.bypass_eligible_lookups == 0, context + ": dual bypass under notify");
            // A shared grant gives every reader S; only region mode has region sharers.
            if (config.read_grant == ReadGrant::Shared)
                check(permission.sharer_present + permission.region_sharer == 0, context + ": shared-grant causes");
            if (config.mode != Mode::Region) check(permission.region_sharer == 0, context + ": region sharers");
            // A dual bypass-eligible lookup is an owner-region lookup with its bit set.
            check(config.mode == Mode::Dual ? m.bypass_eligible_lookups <= m.owner_region_lookups
                                            : m.owner_region_lookups == 0,
                  context + ": owner-region lookups");
        }
    }
    check(passed > 2000, "too few runs passed: " + std::to_string(passed) + ", skipped " + std::to_string(skipped));
}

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
        {"exclusive-traces", exclusive_trace_replay}, {"traffic-traces", traffic_trace_replay},
        {"widths", directed_widths}, {"transitions", directed_transitions},
        {"evictions", directed_evictions}, {"directory", directed_directory},
        {"pointers", directed_pointers}, {"eof", directed_eof}, {"sets-traces", sets_trace_replay},
        {"option-traces", option_trace_replay}, {"software-traces", software_trace_replay},
        {"miss-cause-traces", miss_cause_trace_replay}, {"miss-cause-sums", miss_cause_sums},
        {"bypass-traces", bypass_trace_replay}, {"bypass-properties", bypass_properties},
        {"sectored-traces", sectored_trace_replay}, {"sectored-properties", sectored_properties},
        {"dual-variant-traces", dual_variant_trace_replay}, {"dual-variant-properties", dual_variant_properties}};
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
