#include "dgc/replay.hpp"
#include "dgc/result.hpp"
#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <array>
#include <bitset>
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

// Whether a flat model-only path is a table-search counter.
bool table_search(const std::string& path) {
    return path.compare(0, 22, "directory_line_probes.") == 0 || path.compare(0, 24, "directory_region_probes.") == 0;
}

// Whether a flat model-only path is an oracle counter. Only their own hand counts
// (oracle-counters) give them, so the other hand counts check them only if listed.
bool oracle(const std::string& path) { return path.compare(0, 7, "oracle_") == 0; }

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
    // Two software causes and 4 scalars, then 19 opcodes x 6 causes and 5 links, 4 counts each.
    CHECK(v4_counter_values(metrics.v4_counters()).size() == 2 + 4 + (19 * 6 + 5) * 4);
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
    // Broadcast mode makes no lookups: every miss is a demand that probes all
    // other agents, and every release is a dirty victim's PutM.
    const bool broadcast = config.mode == Mode::Broadcast;
    const auto demands = broadcast ? c.cache_data_misses + c.cache_permission_misses : c.directory_demand_lookups;
    const auto releases = broadcast ? c.dirty_writeback_lines.cache_replacement : c.directory_release_lookups;
    check(!broadcast || (demands == messages(v, Opcode::GetS) + messages(v, Opcode::GetM) +
                                       messages(v, Opcode::Upgrade) &&
                         messages(v, Opcode::ProbeS) + messages(v, Opcode::ProbeI) == (config.agent_count - 1) * demands),
          context + ": broadcast probes");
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
          (config.clean_eviction == CleanEviction::Silent || broadcast ||
           (v.silent_evictions == 0 &&
            (owner_bypass(config) || non_inclusive(config) || v.empty_probe_targets == 0))),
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
        "  \"warmup\": {\n"
        "    \"records\": 0,\n"
        "    \"read_ops\": 0,\n"
        "    \"write_ops\": 0,\n"
        "    \"handoff_ops\": 0\n"
        "  },\n"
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
        "    \"dual_pool_index\": \"modulo\",\n"
        "    \"region_victim_probe\": \"per_line\",\n"
        "    \"region_fill\": \"none\",\n"
        "    \"bypass_resync\": \"none\",\n"
        "    \"bypass_filter_bits\": 0,\n"
        "    \"split_filter_bits\": 0,\n"
        "    \"split_filter_period\": 1,\n"
        "    \"filter_hashes\": 2,\n"
        "    \"hidden_filter_buckets\": 0,\n"
        "    \"hidden_filter_counter_bits\": 4,\n"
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
        "      \"bypass_table_evictions\": 0,\n"
        "      \"bypass_filter_skips\": 0,\n"
        "      \"bypass_grants_filtered\": 0,\n"
        "      \"bypass_filter_clears\": 0\n"
        "    },\n"
        "    \"dual_variant\": {\n"
        "      \"line_entry_merges\": 0,\n"
        "      \"unmerged_single_sharer_victims\": 0,\n"
        "      \"merged_line_upgrades\": 0,\n"
        "      \"pool_peak_entries_live\": 0,\n"
        "      \"region_entries_evicted_by_splits\": 0,\n"
        "      \"line_entries_evicted_by_region_allocations\": 0\n"
        "    },\n"
        "    \"directory_line_probes\": {\n"
        "      \"demand\": 4,\n"
        "      \"release\": 0,\n"
        "      \"internal\": 0\n"
        "    },\n"
        "    \"directory_region_probes\": {\n"
        "      \"demand\": 0,\n"
        "      \"release\": 0,\n"
        "      \"internal\": 0\n"
        "    },\n"
        "    \"unused_prefetched_lines\": 0,\n"
        "    \"hidden_filter\": {\n"
        "      \"hidden_victims\": 0,\n"
        "      \"hidden_victim_copies\": 0,\n"
        "      \"hidden_overflow_victims\": 0,\n"
        "      \"hidden_releases\": 0,\n"
        "      \"hidden_searches\": 0,\n"
        "      \"hidden_search_holders\": 0,\n"
        "      \"hidden_requester_copies\": 0,\n"
        "      \"hidden_empty_searches\": 0,\n"
        "      \"hidden_line_allocations\": 0,\n"
        "      \"peak_hidden_copies\": 0\n"
        "    },\n"
        "    \"oracle_line_private_misses\": 1,\n"
        "    \"oracle_region_private_misses\": 1\n"
        "  }\n"
        "}\n";
    const auto text = out.str();
    CHECK(text.compare(0, start.size(), start) == 0);
    CHECK(text.size() > end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0);
    // An RTL result is the same object with backend rtl, without the warm-up
    // and the model-only counters, and with an rtl object after the counters.
    const RtlRun rtl{1, 2, 3};
    std::ostringstream rtl_out;
    write_result_json(rtl_out, config, replayed, &rtl);
    auto rtl_expected = text;
    const auto warmup = rtl_expected.find("  \"warmup\"");
    rtl_expected.erase(warmup, rtl_expected.find("  \"configuration\"") - warmup);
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
// counter but the oracle counters is checked, 0 unless listed; listed shared
// counters are checked too.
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
            if (!table_search(path)) compare(path, value, !oracle(path));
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

// Every counter of a replay but the traffic entries and the table searches, by
// flat result-JSON path. The hand counts leave the searches out: with every
// option off they follow from the lookups, which table-search-sums checks.
std::map<std::string, std::uint64_t> scalar_counters(const ReplayResult& result) {
    std::map<std::string, std::uint64_t> values;
    for (const auto& item : counter_values(result.counters)) values.insert(item);
    for (const auto& item : v4_counter_values(result.v4_counters))
        if (item.first.compare(0, 8, "traffic_") != 0) values.insert(item);
    for (const auto& item : model_only_counter_values(*result.model_only_counters))
        if (!table_search(item.first)) values.insert(item);
    return values;
}

// A config file with its table on: the owner bypass for a dual config, the
// region buffer for a coarse region one. The hand traces use 4 tags in one set.
Config bypass_config(const std::string& name, std::uint64_t entries = 4, std::uint64_t ways = 4) {
    std::ifstream file(config_path(name));
    check(file.is_open(), "cannot open " + config_path(name));
    auto config = parse_config(file);
    config.owner_bypass_entries = entries;
    config.owner_bypass_ways = ways;
    return config;
}

// A hand-counted run of workloads/tests/<trace>-v1.trace. Every counter outside
// traffic, but the oracle counters, is 0 unless listed. Messages are per opcode over all causes, or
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
        if (found == test.counters.end() && oracle(item.first)) continue;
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
    // The probe filters are off here, so their keys stay 0.
    for (const auto& item : model_only_counter_values({{}, {}, 0, 0, total, {}, {}, {}, 0, {}, 0, 0}))
        if (item.first.compare(0, 7, "bypass.") == 0 && item.first != "bypass.bypass_filter_skips" &&
            item.first != "bypass.bypass_grants_filtered" && item.first != "bypass.bypass_filter_clears")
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
// a run on two tables never counts, and the bypassed-line filter's clears,
// which a run with the filter counts whether or not it skips. The shared
// counters come separately so the caller can first clear or rename the table peaks.
// Runs with different region_lines skip oracle_region_private_misses, whose
// region is R lines.
bool same_counts(const Counters& a, const Counters& b, const Metrics& run_a, const Metrics& run_b,
                 bool same_region_lines = true) {
    // The table searches compare per class over both tables: line mode counts
    // in the line table what sectored entries count in the region table.
    const auto model_only = [&](const Metrics& run) {
        auto values = model_only_counter_values(run.model_only_counters());
        values.erase(std::remove_if(values.begin(), values.end(), [&](const std::pair<std::string, std::uint64_t>& v) {
            return v.first == "dual_variant.pool_peak_entries_live" || v.first == "bypass.bypass_filter_clears" ||
                   table_search(v.first) || (!same_region_lines && v.first == "oracle_region_private_misses");
        }), values.end());
        const auto& line = run.model_only_counters().directory_line_probes;
        const auto& region = run.model_only_counters().directory_region_probes;
        values.emplace_back("demand", line.demand + region.demand);
        values.emplace_back("release", line.release + region.release);
        values.emplace_back("internal", line.internal + region.internal);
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
        check(same_counts(counters_a, counters_b, metrics_a, metrics_b, first.region_lines == second.region_lines),
              at + ": counters differ");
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

// Hand-derived counts from workloads/tests/README.md (Region buffer and region
// fill, the buffer walks), made from the specification before the model ran them.
void region_buffer_trace_replay() {
    using Case = HandCount;
    const Counts s_read{{"read_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 3},
                        {"directory_demand_lookups", 1}, {"memory_line_reads", 3}, {"data_miss_causes.cold", 3},
                        {"bypass.bypassed_misses", 2}, {"peak_region_entries_live", 1}};
    const Links s_read_links{{"cache_to_directory", {2, 20, 0, 20}}, {"directory_to_cache", {2, 20, 64, 84}},
                             {"directory_to_memory", {3, 30, 0, 30}}, {"memory_to_directory", {3, 30, 192, 222}}};
    const std::vector<Case> cases{
        {"region-buffer-s-read", "region-default", bypass_config("region-default"), s_read,
         {{"GetS", 1}, {"GrantS", 1}, {"Commit", 1}, {"CommitAck", 1}, {"MemRead", 3}, {"MemData", 3}},
         s_read_links},
        {"region-buffer-s-read", "region-exclusive", bypass_config("region-exclusive"), s_read,
         {{"GetS", 1}, {"GrantM", 1}, {"Commit", 1}, {"CommitAck", 1}, {"MemRead", 3}, {"MemData", 3}},
         s_read_links},
        {"region-buffer-write", "region-default", bypass_config("region-default"),
         {{"read_ops", 3}, {"write_ops", 2}, {"cache_data_misses", 5}, {"directory_demand_lookups", 3},
          {"memory_line_reads", 5}, {"memory_line_writes", 2}, {"dirty_writeback_lines.coherence", 2},
          {"downgraded_lines", 4}, {"collateral_downgraded_lines", 3}, {"data_miss_causes.cold", 5},
          {"bypass.bypassed_misses", 2}, {"peak_region_entries_live", 1}},
         {{"GetS", 2}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 2}, {"ProbeDone", 1},
          {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 5}, {"MemWrite", 2}, {"MemData", 5}, {"MemAck", 2}},
         {{"cache_to_directory", {9, 90, 128, 218}}, {"directory_to_cache", {7, 70, 192, 262}},
          {"directory_to_memory", {7, 70, 128, 198}}, {"memory_to_directory", {7, 70, 320, 390}}}},
        {"region-buffer-upgrade", "region-permission", bypass_config("region-permission"),
         {{"read_ops", 2}, {"write_ops", 2}, {"cache_data_misses", 3}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 3}, {"memory_line_reads", 3}, {"memory_line_writes", 2},
          {"permission_only_grants", 1}, {"dirty_writeback_lines.coherence", 2}, {"downgraded_lines", 2},
          {"collateral_downgraded_lines", 1}, {"data_miss_causes.cold", 3}, {"permission_miss_causes.shared_grant", 1},
          {"bypass.bypassed_misses", 1}, {"peak_region_entries_live", 1}},
         {{"GetS", 2}, {"Upgrade", 1}, {"GrantS", 2}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 2},
          {"ProbeDone", 1}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 3}, {"MemWrite", 2}, {"MemData", 3},
          {"MemAck", 2}},
         {{"cache_to_directory", {9, 90, 128, 218}}, {"directory_to_cache", {7, 70, 128, 198}},
          {"directory_to_memory", {5, 50, 128, 178}}, {"memory_to_directory", {5, 50, 192, 242}}}},
        {"region-buffer-probe-s", "region-default", bypass_config("region-default"),
         {{"read_ops", 5}, {"write_ops", 2}, {"cache_data_misses", 6}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 4}, {"memory_line_reads", 7}, {"memory_line_writes", 2},
          {"dirty_writeback_lines.coherence", 2}, {"downgraded_lines", 4}, {"collateral_downgraded_lines", 3},
          {"invalidated_lines.coherence", 2}, {"false_invalidated_lines", 2}, {"data_miss_causes.cold", 6},
          {"permission_miss_causes.shared_grant", 1}, {"bypass.bypassed_misses", 3}, {"peak_region_entries_live", 1}},
         {{"GetS", 2}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 2}, {"ProbeS", 2}, {"ProbeI", 1}, {"ProbeData", 2},
          {"ProbeDone", 3}, {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 7}, {"MemWrite", 2}, {"MemData", 7},
          {"MemAck", 2}},
         {{"cache_to_directory", {13, 130, 128, 258}}, {"directory_to_cache", {11, 110, 256, 366}},
          {"directory_to_memory", {9, 90, 128, 218}}, {"memory_to_directory", {9, 90, 448, 538}}}},
        {"region-buffer-probe-i", "region-default", bypass_config("region-default"),
         {{"read_ops", 5}, {"write_ops", 1}, {"cache_data_misses", 6}, {"directory_demand_lookups", 3},
          {"memory_line_reads", 6}, {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1},
          {"downgraded_lines", 2}, {"collateral_downgraded_lines", 2}, {"invalidated_lines.coherence", 1},
          {"false_invalidated_lines", 1}, {"data_miss_causes.cold", 5}, {"data_miss_causes.false_invalidation", 1},
          {"bypass.bypassed_misses", 3}, {"peak_region_entries_live", 1}},
         {{"GetS", 2}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeData", 1},
          {"ProbeDone", 2}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 6}, {"MemWrite", 1}, {"MemData", 6},
          {"MemAck", 1}},
         {{"cache_to_directory", {9, 90, 64, 154}}, {"directory_to_cache", {8, 80, 192, 272}},
          {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}}},
        {"region-buffer-last-line", "region-evict", bypass_config("region-evict"),
         {{"read_ops", 6}, {"write_ops", 1}, {"cache_data_misses", 7}, {"directory_demand_lookups", 5},
          {"directory_release_lookups", 3}, {"memory_line_reads", 7}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"invalidated_lines.cache_replacement", 3},
          {"invalidated_lines.coherence", 2}, {"false_invalidated_lines", 1}, {"data_miss_causes.cold", 6},
          {"data_miss_causes.coherence", 1}, {"bypass.bypassed_misses", 2}, {"peak_region_entries_live", 2}},
         {{"GetS", 4}, {"GetM", 1}, {"PutS", 3}, {"GrantS", 4}, {"GrantM", 1}, {"ReleaseAck", 3}, {"ProbeS", 1},
          {"ProbeI", 1}, {"ProbeData", 1}, {"ProbeDone", 2}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 7},
          {"MemWrite", 1}, {"MemData", 7}, {"MemAck", 1}, {"PutS.cache_replacement", 3},
          {"ReleaseAck.cache_replacement", 3}},
         {{"cache_to_directory", {16, 160, 64, 224}}, {"directory_to_cache", {15, 150, 320, 470}},
          {"directory_to_memory", {8, 80, 64, 144}}, {"memory_to_directory", {8, 80, 448, 528}}}},
        {"region-buffer-replacement", "region-one-entry", bypass_config("region-one-entry"),
         {{"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 5}, {"directory_demand_lookups", 3},
          {"memory_line_reads", 5}, {"memory_line_writes", 1}, {"dirty_writeback_lines.directory_replacement", 1},
          {"invalidated_lines.directory_replacement", 3}, {"region_directory_evictions", 2},
          {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 3}, {"data_miss_causes.directory_replacement", 2},
          {"bypass.bypassed_misses", 2}},
         {{"GetS", 2}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 1}, {"ProbeI", 2}, {"ProbeData", 1}, {"ProbeDone", 2},
          {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 5}, {"MemWrite", 1}, {"MemData", 5}, {"MemAck", 1},
          {"ProbeI.directory_replacement", 2}, {"ProbeData.directory_replacement", 1},
          {"ProbeDone.directory_replacement", 2}, {"MemWrite.directory_replacement", 1},
          {"MemAck.directory_replacement", 1}},
         {{"cache_to_directory", {9, 90, 64, 154}}, {"directory_to_cache", {8, 80, 192, 272}},
          {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}},
        {"region-buffer-capacity", "region-default, 1 tag", bypass_config("region-default", 1, 1),
         {{"read_ops", 4}, {"cache_data_misses", 4}, {"directory_demand_lookups", 3}, {"memory_line_reads", 4},
          {"data_miss_causes.cold", 4}, {"bypass_eligible_lookups", 1}, {"bypass.bypassed_misses", 1},
          {"bypass.bypass_table_evictions", 2}, {"peak_region_entries_live", 2}},
         {{"GetS", 3}, {"GrantS", 3}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 4}, {"MemData", 4}},
         {{"cache_to_directory", {6, 60, 0, 60}}, {"directory_to_cache", {6, 60, 192, 252}},
          {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}}},
        {"region-buffer-silent", "region-silent", bypass_config("region-silent"),
         {{"read_ops", 6}, {"write_ops", 2}, {"cache_data_misses", 8}, {"directory_demand_lookups", 7},
          {"memory_line_reads", 8}, {"memory_line_writes", 2}, {"dirty_writeback_lines.coherence", 2},
          {"downgraded_lines", 2}, {"invalidated_lines.cache_replacement", 3}, {"invalidated_lines.coherence", 1},
          {"false_invalidated_lines", 1}, {"silent_evictions", 3}, {"empty_probe_targets", 1},
          {"data_miss_causes.cold", 8}, {"bypass.bypassed_misses", 1}, {"peak_region_entries_live", 3}},
         {{"GetS", 5}, {"GetM", 2}, {"GrantS", 5}, {"GrantM", 2}, {"ProbeS", 2}, {"ProbeI", 2}, {"ProbeData", 2},
          {"ProbeDone", 4}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 8}, {"MemWrite", 2}, {"MemData", 8},
          {"MemAck", 2}},
         {{"cache_to_directory", {20, 200, 128, 328}}, {"directory_to_cache", {18, 180, 448, 628}},
          {"directory_to_memory", {10, 100, 128, 228}}, {"memory_to_directory", {10, 100, 512, 612}}}},
        {"region-buffer-forward", "region-forward", bypass_config("region-forward"),
         {{"read_ops", 3}, {"write_ops", 1}, {"cache_data_misses", 4}, {"directory_demand_lookups", 2},
          {"memory_line_reads", 3}, {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1},
          {"forwarded_lines", 1}, {"downgraded_lines", 1}, {"data_miss_causes.cold", 4},
          {"bypass.bypassed_misses", 2}, {"peak_region_entries_live", 1}},
         {{"GetS", 1}, {"GetM", 1}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 1}, {"ProbeDone", 1}, {"FwdData", 1},
          {"Commit", 2}, {"CommitAck", 2}, {"MemRead", 3}, {"MemWrite", 1}, {"MemData", 3}, {"MemAck", 1}},
         {{"cache_to_directory", {6, 60, 64, 124}}, {"directory_to_cache", {4, 40, 64, 104}},
          {"cache_to_cache", {1, 10, 64, 74}}, {"directory_to_memory", {4, 40, 64, 104}},
          {"memory_to_directory", {4, 40, 192, 232}}}},
        {"region-buffer-sharer-cause", "region-exclusive", bypass_config("region-exclusive"),
         {{"read_ops", 3}, {"write_ops", 1}, {"cache_data_misses", 3}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 3}, {"memory_line_reads", 4}, {"downgraded_lines", 1},
          {"collateral_downgraded_lines", 1}, {"invalidated_lines.coherence", 1}, {"false_invalidated_lines", 1},
          {"data_miss_causes.cold", 3}, {"permission_miss_causes.region_sharer", 1}, {"bypass.bypassed_misses", 1},
          {"peak_region_entries_live", 1}},
         {{"GetS", 2}, {"GetM", 1}, {"GrantS", 1}, {"GrantM", 2}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeDone", 2},
          {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 4}, {"MemData", 4}},
         {{"cache_to_directory", {8, 80, 0, 80}}, {"directory_to_cache", {8, 80, 192, 272}},
          {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}}},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);
}

// A config file with the region fill on, and the region buffer's one set of
// tags when tags is not 0.
Config fill_config(const std::string& name, std::uint64_t tags = 0) {
    auto config = bypass_config(name, tags, tags == 0 ? 1 : tags);
    config.region_fill = RegionFill::Region;
    return config;
}

// Hand-derived counts from workloads/tests/README.md (Region buffer and region
// fill, the fill walks), made from the specification before the model ran them.
void region_fill_trace_replay() {
    using Case = HandCount;
    const Counts grant{{"read_ops", 4}, {"write_ops", 2}, {"cache_read_hits", 2}, {"cache_write_hits", 1},
                       {"cache_data_misses", 2}, {"cache_permission_misses", 1}, {"directory_demand_lookups", 3},
                       {"memory_line_reads", 9}, {"memory_line_writes", 2}, {"dirty_writeback_lines.coherence", 2},
                       {"downgraded_lines", 4}, {"collateral_downgraded_lines", 3},
                       {"permission_miss_causes.shared_grant", 1}, {"data_miss_causes.cold", 2},
                       {"peak_region_entries_live", 1}};
    const std::vector<Case> cases{
        {"region-fill-grant", "region-default", fill_config("region-default"), grant,
         {{"GetS", 2}, {"GetM", 1}, {"GrantS", 2}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 2}, {"ProbeDone", 1},
          {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 9}, {"MemWrite", 2}, {"MemData", 9}, {"MemAck", 2},
          {"MemRead.prefetch", 6}, {"MemData.prefetch", 6}, {"total.prefetch", 12}},
         {{"cache_to_directory", {9, 90, 128, 218}}, {"directory_to_cache", {7, 70, 192, 262}},
          {"directory_to_memory", {11, 110, 128, 238}}, {"memory_to_directory", {11, 110, 576, 686}}}},
        {"region-fill-grant", "region-exclusive", fill_config("region-exclusive"),
         with(grant, {{"cache_write_hits", 2}, {"cache_permission_misses", 0}, {"directory_demand_lookups", 2},
                      {"memory_line_reads", 8}, {"permission_miss_causes.shared_grant", 0}}),
         {{"GetS", 2}, {"GrantS", 1}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 2}, {"ProbeDone", 1},
          {"Commit", 2}, {"CommitAck", 2}, {"MemRead", 8}, {"MemWrite", 2}, {"MemData", 8}, {"MemAck", 2},
          {"MemRead.prefetch", 6}, {"MemData.prefetch", 6}, {"total.prefetch", 12}},
         {{"cache_to_directory", {7, 70, 128, 198}}, {"directory_to_cache", {5, 50, 128, 178}},
          {"directory_to_memory", {10, 100, 128, 228}}, {"memory_to_directory", {10, 100, 512, 612}}}},
        {"region-fill-grant", "region-permission", fill_config("region-permission"),
         with(grant, {{"memory_line_reads", 8}, {"permission_only_grants", 1}}),
         {{"GetS", 2}, {"Upgrade", 1}, {"GrantS", 2}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 2},
          {"ProbeDone", 1}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 8}, {"MemWrite", 2}, {"MemData", 8},
          {"MemAck", 2}, {"MemRead.prefetch", 6}, {"MemData.prefetch", 6}, {"total.prefetch", 12}},
         {{"cache_to_directory", {9, 90, 128, 218}}, {"directory_to_cache", {7, 70, 128, 198}},
          {"directory_to_memory", {10, 100, 128, 228}}, {"memory_to_directory", {10, 100, 512, 612}}}},
        {"region-fill-evict", "region-evict", fill_config("region-evict"),
         {{"read_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 3}, {"directory_demand_lookups", 3},
          {"directory_release_lookups", 4}, {"memory_line_reads", 6}, {"invalidated_lines.cache_replacement", 4},
          {"unused_prefetched_lines", 1}, {"data_miss_causes.cold", 2}, {"data_miss_causes.cache_replacement", 1},
          {"peak_region_entries_live", 2}},
         {{"GetS", 3}, {"PutS", 4}, {"GrantS", 3}, {"ReleaseAck", 4}, {"Commit", 3}, {"CommitAck", 3},
          {"MemRead", 6}, {"MemData", 6}, {"PutS.cache_replacement", 4}, {"ReleaseAck.cache_replacement", 4},
          {"MemRead.prefetch", 3}, {"MemData.prefetch", 3}},
         {{"cache_to_directory", {10, 100, 0, 100}}, {"directory_to_cache", {10, 100, 192, 292}},
          {"directory_to_memory", {6, 60, 0, 60}}, {"memory_to_directory", {6, 60, 384, 444}}}},
        {"region-fill-victims", "region-default", fill_config("region-default"),
         {{"read_ops", 2}, {"write_ops", 2}, {"cache_data_misses", 4}, {"directory_demand_lookups", 4},
          {"directory_release_lookups", 8}, {"memory_line_reads", 16}, {"memory_line_writes", 1},
          {"invalidated_lines.cache_replacement", 8}, {"dirty_writeback_lines.cache_replacement", 1},
          {"unused_prefetched_lines", 6}, {"data_miss_causes.cold", 3}, {"data_miss_causes.cache_replacement", 1},
          {"peak_region_entries_live", 3}},
         {{"GetS", 2}, {"GetM", 2}, {"PutS", 7}, {"PutM", 1}, {"GrantS", 2}, {"GrantM", 2}, {"ReleaseAck", 8},
          {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 16}, {"MemWrite", 1}, {"MemData", 16}, {"MemAck", 1},
          {"MemRead.prefetch", 12}, {"MemData.prefetch", 12}, {"total.cache_replacement", 18}},
         {{"cache_to_directory", {16, 160, 64, 224}}, {"directory_to_cache", {16, 160, 256, 416}},
          {"directory_to_memory", {17, 170, 64, 234}}, {"memory_to_directory", {17, 170, 1024, 1194}}}},
        {"region-fill-silent", "region-silent", fill_config("region-silent"),
         {{"read_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 3}, {"directory_demand_lookups", 3},
          {"memory_line_reads", 6}, {"silent_evictions", 4}, {"invalidated_lines.cache_replacement", 4},
          {"unused_prefetched_lines", 1}, {"bypass_eligible_lookups", 1}, {"data_miss_causes.cold", 3},
          {"peak_region_entries_live", 2}},
         {{"GetS", 3}, {"GrantS", 3}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 6}, {"MemData", 6},
          {"MemRead.prefetch", 3}, {"MemData.prefetch", 3}},
         {{"cache_to_directory", {6, 60, 0, 60}}, {"directory_to_cache", {6, 60, 192, 252}},
          {"directory_to_memory", {6, 60, 0, 60}}, {"memory_to_directory", {6, 60, 384, 444}}}},
        {"region-fill-probe", "region-exclusive", fill_config("region-exclusive"),
         {{"read_ops", 5}, {"write_ops", 2}, {"cache_read_hits", 2}, {"cache_data_misses", 3},
          {"cache_permission_misses", 2}, {"directory_demand_lookups", 5}, {"memory_line_reads", 14},
          {"memory_line_writes", 1}, {"dirty_writeback_lines.coherence", 1}, {"downgraded_lines", 8},
          {"collateral_downgraded_lines", 6}, {"invalidated_lines.coherence", 8}, {"false_invalidated_lines", 6},
          {"unused_prefetched_lines", 4}, {"data_miss_causes.cold", 2}, {"data_miss_causes.false_invalidation", 1},
          {"permission_miss_causes.sharer_present", 2}, {"peak_region_entries_live", 1}},
         {{"GetS", 3}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 3}, {"ProbeS", 2}, {"ProbeI", 2}, {"ProbeData", 1},
          {"ProbeDone", 4}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 14}, {"MemWrite", 1}, {"MemData", 14},
          {"MemAck", 1}, {"MemRead.prefetch", 9}, {"MemData.prefetch", 9}},
         {{"cache_to_directory", {15, 150, 64, 214}}, {"directory_to_cache", {14, 140, 320, 460}},
          {"directory_to_memory", {15, 150, 64, 214}}, {"memory_to_directory", {15, 150, 896, 1046}}}},
        {"region-fill-forward", "region-forward", fill_config("region-forward"),
         {{"read_ops", 2}, {"write_ops", 1}, {"cache_read_hits", 1}, {"cache_data_misses", 2},
          {"directory_demand_lookups", 2}, {"memory_line_reads", 7}, {"memory_line_writes", 1},
          {"downgraded_lines", 4}, {"collateral_downgraded_lines", 3}, {"dirty_writeback_lines.coherence", 1},
          {"forwarded_lines", 1}, {"data_miss_causes.cold", 2}, {"peak_region_entries_live", 1}},
         {{"GetS", 1}, {"GetM", 1}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeData", 1}, {"ProbeDone", 1}, {"FwdData", 1},
          {"Commit", 2}, {"CommitAck", 2}, {"MemRead", 7}, {"MemWrite", 1}, {"MemData", 7}, {"MemAck", 1},
          {"MemRead.prefetch", 6}, {"MemData.prefetch", 6}},
         {{"cache_to_directory", {6, 60, 64, 124}}, {"directory_to_cache", {4, 40, 64, 104}},
          {"cache_to_cache", {1, 10, 64, 74}}, {"directory_to_memory", {8, 80, 64, 144}},
          {"memory_to_directory", {8, 80, 448, 528}}}},
        {"region-fill-bypass", "region-evict with 4 tags", fill_config("region-evict", 4),
         {{"read_ops", 3}, {"cache_data_misses", 3}, {"directory_demand_lookups", 1},
          {"directory_release_lookups", 2}, {"memory_line_reads", 4}, {"invalidated_lines.cache_replacement", 2},
          {"unused_prefetched_lines", 1}, {"bypass.bypassed_misses", 2}, {"data_miss_causes.cold", 3},
          {"peak_region_entries_live", 1}},
         {{"GetS", 1}, {"PutS", 2}, {"GrantS", 1}, {"ReleaseAck", 2}, {"Commit", 1}, {"CommitAck", 1},
          {"MemRead", 4}, {"MemData", 4}, {"PutS.cache_replacement", 2}, {"MemRead.prefetch", 1},
          {"MemData.prefetch", 1}},
         {{"cache_to_directory", {4, 40, 0, 40}}, {"directory_to_cache", {4, 40, 64, 104}},
          {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}}},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);
}

// 0011's exact form, stronger than the buffer invariant's "at least": an S tag
// only with its region S, an M tag only with M, {agent} (the invariant checks
// the agent's registration).
void check_tag_form(const ModelSnapshot& s, const std::string& at) {
    for (const auto& table : s.bypass_tables)
        for (const auto& tag : table.slots) {
            if (!tag.valid) continue;
            const auto* found = entry(s, tag.base);
            check(found && found->state == (tag.m ? DirectoryState::M : DirectoryState::S),
                  at + ": a tag's permission differs from its region's state");
        }
}

// Coarse region configs for the buffer tests: every file in configs/region, and
// region-silent with read_grant: exclusive.
std::vector<std::pair<std::string, Config>> coarse_region_configs() {
    std::vector<std::pair<std::string, Config>> configs;
    for (const auto& path : files("configs/region", ".yml")) {
        std::ifstream config_file(path);
        configs.emplace_back(path, parse_config(config_file));
    }
    auto silent_exclusive = config_file("region-silent");
    silent_exclusive.read_grant = ReadGrant::Exclusive;
    configs.emplace_back(config_path("region-silent") + " with read_grant: exclusive", silent_exclusive);
    return configs;
}

// Region buffer properties (0011, Tests) on every test trace and the generated
// random traces (DGC_REPLAY_TEST_TRACES), on every coarse region config with
// small tables. Each record is applied with the buffer off and on: the read
// bytes agree, and the buffer run passes the invariants (the buffer invariant
// among them), the full scoreboard check and the exact tag form after every
// record. Lookups plus bypassed misses equal the misses; under notify no probe
// is empty; the bypass keys other than the buffer's two, and the owner-region
// lookups, are 0. Summed over the generated traces, S and M tags must both
// serve misses, and tags must be evicted for capacity.
void region_buffer_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    const std::vector<std::pair<std::uint64_t, std::uint64_t>> tables{{1, 1}, {2, 2}, {4, 2}};
    std::map<std::string, std::uint64_t> total;
    std::uint64_t passed = 0;
    for (const auto& trace_path : traces)
        for (const auto& item : coarse_region_configs())
            for (const auto& table : tables) {
                std::ifstream trace_file(trace_path);
                const auto& off = item.second;
                auto on = off;
                on.owner_bypass_entries = table.first;
                on.owner_bypass_ways = table.second;
                const auto context = trace_path + " on " + item.first + " with " + std::to_string(table.first) +
                                     " tags in " + std::to_string(table.second) + " ways";
                std::vector<TraceRecord> records;
                try {
                    records = parse_trace(trace_file, off);
                    replay(off, records);
                } catch (const std::exception&) {
                    continue; // Too many agents for the config, or a negative test.
                }
                CoherenceModel off_model(off), on_model(on);
                ByteScoreboard board(on);
                Metrics metrics(on);
                std::uint64_t s_fills = 0, m_fills = 0;
                for (const auto& record : records) {
                    const auto at = context + " seq " + std::to_string(record.seq);
                    const auto expected = off_model.apply(record, false);
                    StepResult result;
                    try {
                        result = on_model.apply(record, false);
                        board.observe(record, result, on_model.snapshot(), true);
                        metrics.observe(result);
                    } catch (const std::exception& e) {
                        throw std::runtime_error(at + ": " + e.what());
                    }
                    check(result.read_bytes == expected.read_bytes, at + ": read bytes differ");
                    check_tag_form(on_model.snapshot(), at);
                    for (const auto& e : result.events)
                        if (e.kind == EventKind::BypassFill) ++(e.found_entry->state == DirectoryState::S ? s_fills : m_fills);
                }
                const ReplayResult run{metrics.counters(), metrics.v4_counters(), records.size(), on_model.snapshot(),
                                       metrics.model_only_counters()};
                check_traffic_totals(on, run, context);
                const auto& c = run.counters;
                const auto& b = run.model_only_counters->bypass;
                check(c.cache_data_misses + c.cache_permission_misses == c.directory_demand_lookups + b.bypassed_misses,
                      context + ": lookups plus bypassed misses");
                check(on.clean_eviction == CleanEviction::Silent || run.v4_counters.empty_probe_targets == 0,
                      context + ": an empty probe under notify");
                check(b.bypassed_misses == s_fills + m_fills, context + ": bypassed misses");
                for (const auto& value : model_only_counter_values(*run.model_only_counters))
                    if ((value.first.compare(0, 7, "bypass.") == 0 && value.first != "bypass.bypassed_misses" &&
                         value.first != "bypass.bypass_table_evictions") || value.first == "owner_region_lookups")
                        check(value.second == 0, context + ": " + value.first + " is not 0");
                ++passed;
                if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                total["S-tag fills"] += s_fills;
                total["M-tag fills"] += m_fills;
                total["tag evictions"] += b.bypass_table_evictions;
            }
    for (const auto& item : total) check(item.second > 0, "never exercised by the generated traces: " + item.first);
    check(total.size() == 3 && passed > 1000, "too few runs passed: " + std::to_string(passed));
}

// 0011's buffer equivalence: under round_robin, with one set of tags for every
// region the trace touches (so no tag is dropped for capacity), a buffer run
// equals the plain coarse region run after every record in read bytes, probe
// order, caches, directory slots and their replacement state, and transaction
// IDs. Its counters equal the plain run's once each plain step whose miss the
// buffer served loses its demand's GetS or GetM, grant, Commit and CommitAck
// and its region-table demand search, and counts as a bypass fill classified
// from the entry its lookup found. Every such plain step finds the requester
// registered with permission and sends no probe, so bypassed_misses equals the
// plain run's bypass_eligible_lookups, and the buffer run's is 0.
void region_buffer_equivalence() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) traces.push_back(path);
    std::uint64_t passed = 0, bypassed = 0;
    for (const auto& trace_path : traces)
        for (const auto& item : coarse_region_configs()) {
            const auto& plain = item.second;
            if (plain.replacement != Replacement::RoundRobin) continue;
            std::ifstream trace_file(trace_path);
            std::vector<TraceRecord> records;
            std::uint64_t eligible = 0;
            try {
                records = parse_trace(trace_file, plain);
                eligible = replay(plain, records).model_only_counters->bypass_eligible_lookups;
            } catch (const std::exception&) {
                continue;
            }
            std::set<std::uint64_t> regions;
            for (const auto& record : records)
                if (record.op != Op::Handoff)
                    regions.insert(record.address - record.address % (plain.line_bytes * plain.region_lines));
            auto buffer = plain;
            buffer.owner_bypass_entries = buffer.owner_bypass_ways = std::max<std::size_t>(regions.size(), 1);
            const auto context = trace_path + " on " + item.first + " against the region buffer";
            CoherenceModel a(plain), b(buffer);
            ByteScoreboard board(buffer);
            Metrics metrics_a(plain), metrics_b(buffer);
            for (const auto& record : records) {
                const auto at = context + " seq " + std::to_string(record.seq);
                StepResult x, y;
                try {
                    x = a.apply(record, false);
                    y = b.apply(record, false);
                    board.observe(record, y, b.snapshot(), true);
                } catch (const std::exception& e) {
                    throw std::runtime_error(at + ": " + e.what());
                }
                check(x.read_bytes == y.read_bytes, at + ": read bytes differ");
                check(probes(x) == probes(y), at + ": probe order differs");
                if (count(y, EventKind::BypassFill) == 1) {
                    const auto demand = std::find_if(x.events.begin(), x.events.end(), [](const Event& e) {
                        return e.kind == EventKind::GetS || e.kind == EventKind::GetM;
                    });
                    check(demand != x.events.end(), at + ": a bypassed miss with no lookup in the plain run");
                    auto fill = *demand;
                    fill.kind = EventKind::BypassFill;
                    const auto skipped = [](const Event& e) {
                        return e.kind == EventKind::GetS || e.kind == EventKind::GetM || e.kind == EventKind::GrantS ||
                               e.kind == EventKind::GrantM || e.kind == EventKind::Commit ||
                               e.kind == EventKind::CommitAck;
                    };
                    x.events.erase(std::remove_if(x.events.begin(), x.events.end(), skipped), x.events.end());
                    x.events.push_back(fill);
                    --x.region_searches.demand;
                    ++bypassed;
                }
                metrics_a.observe(x);
                metrics_b.observe(y);
                const auto& p = a.snapshot();
                const auto& q = b.snapshot();
                check(same_caches(p, q), at + ": caches differ");
                bool same_directory = p.directory.size() == q.directory.size() &&
                                      p.directory_replacement.next_way == q.directory_replacement.next_way &&
                                      p.next_transaction_id == q.next_transaction_id;
                for (std::size_t i = 0; same_directory && i < p.directory.size(); ++i)
                    same_directory = p.directory[i].valid == q.directory[i].valid &&
                                     p.directory[i].base == q.directory[i].base &&
                                     p.directory[i].state == q.directory[i].state &&
                                     p.directory[i].mask == q.directory[i].mask;
                check(same_directory, at + ": directory state or transaction IDs differ");
                check(same_counts(metrics_a.counters(), metrics_b.counters(), metrics_a, metrics_b),
                      at + ": counters differ");
            }
            const auto& with = metrics_b.model_only_counters();
            check(with.bypass.bypassed_misses == eligible && with.bypass_eligible_lookups == 0 &&
                  with.bypass.bypass_table_evictions == 0, context + ": bypassed misses are not the eligible lookups");
            ++passed;
        }
    check(bypassed > 0 && passed > 1000, "too few runs: " + std::to_string(passed));
}

// Region fill properties (0014, Tests) on every test trace and the generated
// random traces (DGC_REPLAY_TEST_TRACES):
// - every coarse region config, with the region buffer off and with 2 tags in 2
//   ways: each record is applied with the fill off and on, and the read bytes
//   agree; the fill run passes the invariants (the buffer invariant among them)
//   and the full scoreboard check after every record. A fill line is read by a
//   prefetch MemRead after the record's CommitAck, lies in the target's region,
//   and stays installed clean at the grant's permission (M after a GrantM or
//   for a WRITE, else S); a record without a grant fills nothing. The prefetch
//   MemReads equal the fill lines, unused fills are at most the fills, lookups
//   plus bypassed misses equal the misses, under notify no probe is empty, and
//   the bypass keys other than the buffer's two are 0. Summed over the
//   generated traces, S and M fills, fill victims, skipped lines and unused
//   fills must all occur;
// - region_fill is inactive in line and software modes and with sectored
//   entries: every such config run with the fill on equals its run with it off
//   after every record.
void region_fill_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    std::map<std::string, std::uint64_t> total;
    std::uint64_t passed = 0;
    for (const auto& trace_path : traces)
        for (const auto& item : coarse_region_configs())
            for (const std::uint64_t tags : {0, 2}) {
                std::ifstream trace_file(trace_path);
                const auto& off = item.second;
                auto on = off;
                on.owner_bypass_entries = tags;
                on.owner_bypass_ways = tags == 0 ? 1 : tags;
                on.region_fill = RegionFill::Region;
                const auto context = trace_path + " on " + item.first + " with the fill and " +
                                     std::to_string(tags) + " tags";
                std::vector<TraceRecord> records;
                try {
                    records = parse_trace(trace_file, off);
                    replay(off, records);
                } catch (const std::exception&) {
                    continue; // Too many agents for the config, or a negative test.
                }
                CoherenceModel off_model(off), on_model(on);
                ByteScoreboard board(on);
                Metrics metrics(on);
                std::map<std::string, std::uint64_t> run;
                const auto region_bytes = on.line_bytes * on.region_lines;
                for (const auto& record : records) {
                    const auto at = context + " seq " + std::to_string(record.seq);
                    const auto base = record.address - record.address % region_bytes;
                    std::uint64_t held = 0; // The requester's lines of the target's region before the record.
                    for (const auto& slot : on_model.snapshot().caches.at(record.agent).slots)
                        if (slot.state != CacheState::I && slot.line - slot.line % region_bytes == base) ++held;
                    const auto expected = off_model.apply(record, false);
                    StepResult result;
                    try {
                        result = on_model.apply(record, false);
                        board.observe(record, result, on_model.snapshot(), true);
                        metrics.observe(result);
                    } catch (const std::exception& e) {
                        throw std::runtime_error(at + ": " + e.what());
                    }
                    check(result.read_bytes == expected.read_bytes, at + ": read bytes differ");
                    const auto& events = result.events;
                    const auto commit_ack = std::find_if(events.begin(), events.end(), [](const Event& e) {
                        return e.kind == EventKind::CommitAck;
                    });
                    const bool m_grant = record.op == Op::Write || count(result, EventKind::GrantM) == 1;
                    std::uint64_t fills = 0;
                    for (auto e = events.begin(); e != events.end(); ++e) {
                        if (e->kind == EventKind::MemRead && e->cause == Cause::Prefetch) ++run["prefetch reads"];
                        const bool fill_victim = e->kind == EventKind::PutS || e->kind == EventKind::PutM ||
                                                 e->kind == EventKind::SilentEviction;
                        if (fill_victim && commit_ack != events.end() && e > commit_ack) ++run["fill victims"];
                        if (e->kind != EventKind::PrefetchFill) continue;
                        ++fills;
                        check(commit_ack != events.end() && e > commit_ack, at + ": a fill without a grant before it");
                        check(e - events.begin() >= 2 && (e - 1)->kind == EventKind::MemData &&
                                  (e - 1)->cause == Cause::Prefetch && (e - 2)->kind == EventKind::MemRead &&
                                  (e - 2)->cause == Cause::Prefetch && (e - 1)->transaction->id == e->transaction->id,
                              at + ": a fill line without its prefetch read");
                        check(e->line - e->line % region_bytes == base && e->line != record.address -
                                  record.address % on.line_bytes, at + ": a fill line outside the region");
                        const auto& cache = on_model.snapshot().caches.at(record.agent);
                        const auto slot = find_cache_slot(on, cache, e->line);
                        check(slot != cache.slots.size() && !cache.slots[slot].dirty &&
                                  cache.slots[slot].state == (m_grant ? CacheState::M : CacheState::S),
                              at + ": a fill line not installed clean at the grant's permission");
                        ++run[m_grant ? "M fills" : "S fills"];
                    }
                    run["fill lines"] += fills;
                    // The fill takes every line of the region but the target and
                    // the held ones (fewer if the demand's victim was one), so
                    // fewer lines in all means it skipped some.
                    if (commit_ack != events.end() &&
                        held + (events.front().kind == EventKind::DataMiss) + fills < on.region_lines)
                        ++run["skipped lines"];
                }
                const ReplayResult replayed{metrics.counters(), metrics.v4_counters(), records.size(),
                                            on_model.snapshot(), metrics.model_only_counters()};
                check_traffic_totals(on, replayed, context);
                const auto& c = replayed.counters;
                const auto& m = *replayed.model_only_counters;
                const auto prefetch_reads = replayed.v4_counters.traffic_by_opcode[static_cast<std::size_t>(
                    Opcode::MemRead)][static_cast<std::size_t>(Cause::Prefetch)].messages;
                check(prefetch_reads == run["fill lines"] && run["prefetch reads"] == run["fill lines"],
                      context + ": prefetch reads are not the fill lines");
                check(m.unused_prefetched_lines <= run["fill lines"], context + ": more unused fills than fills");
                check(c.cache_data_misses + c.cache_permission_misses ==
                          c.directory_demand_lookups + m.bypass.bypassed_misses,
                      context + ": lookups plus bypassed misses");
                check(on.clean_eviction == CleanEviction::Silent || replayed.v4_counters.empty_probe_targets == 0,
                      context + ": an empty probe under notify");
                for (const auto& value : model_only_counter_values(m))
                    if ((value.first.compare(0, 7, "bypass.") == 0 && value.first != "bypass.bypassed_misses" &&
                         value.first != "bypass.bypass_table_evictions") || value.first == "owner_region_lookups")
                        check(value.second == 0, context + ": " + value.first + " is not 0");
                ++passed;
                if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                for (const auto* key : {"S fills", "M fills", "fill victims", "skipped lines"}) total[key] += run[key];
                total["unused fills"] += m.unused_prefetched_lines;
            }
    for (const auto& item : total) check(item.second > 0, "never exercised by the generated traces: " + item.first);
    check(total.size() == 5 && passed > 1000, "too few runs passed: " + std::to_string(passed));

    // Inactive: line and software configs, and every region config made sectored.
    std::vector<std::pair<std::string, Config>> inactive;
    for (const auto* dir : {"configs/line", "configs/software"})
        for (const auto& path : files(dir, ".yml")) {
            std::ifstream config_file(path);
            inactive.emplace_back(path, parse_config(config_file));
        }
    for (const auto& item : coarse_region_configs())
        inactive.emplace_back(item.first + " sectored", sectored_config(item.second));
    std::uint64_t equal = 0;
    for (const auto& trace_path : files("workloads/tests", ".trace"))
        for (const auto& item : inactive) {
            auto on = item.second;
            on.region_fill = RegionFill::Region;
            if (lockstep(trace_path, item.second, on, trace_path + " on " + item.first + " with the fill inactive",
                         [](Counters&, Counters&) {}))
                ++equal;
        }
    check(equal > 1000, "too few inactive runs: " + std::to_string(equal));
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
                             "    },\n") != std::string::npos,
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
// an 8-slot 4-way pool, and with the hashed index on a 32-slot 2-way pool and,
// with merge, an 8-slot 2-way pool:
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
                auto pool_hash = with_pool(off, 32, 2), both_hash = merge_on(with_pool(off, 8, 2));
                pool_hash.dual_pool_index = both_hash.dual_pool_index = PoolIndex::Hash;
                const std::vector<std::pair<std::string, Config>> variants{
                    {"merge", merge_on(off)}, {"pool", with_pool(off, 4, 2)}, {"both", merge_on(with_pool(off, 8, 4))},
                    {"pool hash", pool_hash}, {"both hash", both_hash}};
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
    for (const auto& item : model_only_counter_values({{}, {}, 0, 0, {}, total, {}, {}, 0, {}, 0, 0}))
        if (item.first.compare(0, 13, "dual_variant.") == 0)
            check(item.second > 0, "never exercised by the generated traces: " + item.first);
    check(passed > 1000 && merge_equal > 100 && pool_equal > 100,
          "too few runs: " + std::to_string(passed) + " passed, " + std::to_string(merge_equal) +
              " merge equalities, " + std::to_string(pool_equal) + " pool equalities");
}

// The valid pool slots in slot order, each as slot:L<line> or slot:R<region>
// with the base in hex.
std::string pool_slots(const ModelSnapshot& s) {
    std::ostringstream out;
    out << std::hex;
    for (std::size_t slot = 0; slot < s.directory.size(); ++slot) {
        if (s.directory[slot].valid) out << std::dec << slot << ":L" << std::hex << s.directory[slot].base << ' ';
        if (s.dual_regions[slot].valid) out << std::dec << slot << ":R" << std::hex << s.dual_regions[slot].base << ' ';
    }
    return out.str();
}

// Hand-derived counts from workloads/tests/README.md (Hashed pool index), made
// from the specification before the model had the hashed index: both traces on
// dual-default with a 2-way pool, under modulo and hash. Counters cannot tell
// every wrong index from the right one, so the pool's slots are checked after
// every record too, and the demand table searches. Under hash neither trace
// replaces an entry, so each equals the two-table run; dual-variant-pool-sets
// keeps its modulo counts under hash, with its entries in the hashed sets.
void pool_hash_trace_replay() {
    const auto pool = [](std::uint64_t entries, PoolIndex index) {
        auto config = with_pool(config_file("dual-default"), entries, 2);
        config.dual_pool_index = index;
        return config;
    };
    const auto regions_modulo = pool(8, PoolIndex::Modulo), regions_hash = pool(8, PoolIndex::Hash);
    const auto conflict_modulo = pool(32, PoolIndex::Modulo), conflict_hash = pool(32, PoolIndex::Hash);
    const std::vector<HandCount> cases{
        {"pool-hash-regions", "dual-default, 8-slot 2-way pool, modulo", regions_modulo,
         {{"read_ops", 1}, {"write_ops", 3}, {"cache_data_misses", 4}, {"directory_demand_lookups", 4},
          {"memory_line_reads", 4}, {"memory_line_writes", 2}, {"invalidated_lines.directory_replacement", 2},
          {"dirty_writeback_lines.directory_replacement", 2}, {"region_directory_evictions", 2},
          {"peak_region_entries_live", 2}, {"data_miss_causes.cold", 3}, {"data_miss_causes.directory_replacement", 1},
          {"dual_variant.pool_peak_entries_live", 2}},
         {{"GetS", 1}, {"GetM", 3}, {"GrantM", 4}, {"ProbeI", 2}, {"ProbeData", 2}, {"ProbeDone", 2}, {"Commit", 4},
          {"CommitAck", 4}, {"MemRead", 4}, {"MemWrite", 2}, {"MemData", 4}, {"MemAck", 2}, {"total.coherence", 24},
          {"total.directory_replacement", 10}},
         {{"cache_to_directory", {12, 120, 128, 248}}, {"directory_to_cache", {10, 100, 256, 356}},
          {"directory_to_memory", {6, 60, 128, 188}}, {"memory_to_directory", {6, 60, 256, 316}}}},
        {"pool-hash-regions", "dual-default, 8-slot 2-way pool, hash", regions_hash,
         {{"read_ops", 1}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 3},
          {"directory_demand_lookups", 3}, {"memory_line_reads", 3}, {"peak_region_entries_live", 3},
          {"data_miss_causes.cold", 3}, {"dual_variant.pool_peak_entries_live", 3}},
         {{"GetM", 3}, {"GrantM", 3}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 3}, {"MemData", 3},
          {"total.coherence", 18}},
         {{"cache_to_directory", {6, 60, 0, 60}}, {"directory_to_cache", {6, 60, 192, 252}},
          {"directory_to_memory", {3, 30, 0, 30}}, {"memory_to_directory", {3, 30, 192, 222}}}},
        {"pool-hash-conflict", "dual-default, 32-slot 2-way pool, modulo", conflict_modulo,
         {{"read_ops", 5}, {"write_ops", 4}, {"cache_data_misses", 9}, {"directory_demand_lookups", 9},
          {"memory_line_reads", 9}, {"memory_line_writes", 4}, {"downgraded_lines", 4},
          {"dirty_writeback_lines.coherence", 4}, {"invalidated_lines.split_replacement", 4},
          {"split_line_allocations", 4}, {"split_owner_transfers", 4}, {"line_directory_evictions", 2},
          {"peak_line_entries_live", 2}, {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 8},
          {"data_miss_causes.split_replacement", 1}, {"dual_variant.pool_peak_entries_live", 3}},
         {{"GetS", 5}, {"GetM", 4}, {"GrantS", 4}, {"GrantM", 5}, {"ProbeS", 4}, {"ProbeI", 4}, {"ProbeData", 4},
          {"ProbeDone", 8}, {"Commit", 9}, {"CommitAck", 9}, {"MemRead", 9}, {"MemWrite", 4}, {"MemData", 9},
          {"MemAck", 4}, {"total.coherence", 74}, {"total.split_replacement", 8}},
         {{"cache_to_directory", {30, 300, 256, 556}}, {"directory_to_cache", {26, 260, 576, 836}},
          {"directory_to_memory", {13, 130, 256, 386}}, {"memory_to_directory", {13, 130, 576, 706}}}},
        {"pool-hash-conflict", "dual-default, 32-slot 2-way pool, hash", conflict_hash,
         {{"read_ops", 5}, {"write_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 8},
          {"directory_demand_lookups", 8}, {"memory_line_reads", 8}, {"memory_line_writes", 4},
          {"downgraded_lines", 4}, {"dirty_writeback_lines.coherence", 4}, {"split_line_allocations", 4},
          {"split_owner_transfers", 4}, {"peak_line_entries_live", 4}, {"peak_region_entries_live", 1},
          {"data_miss_causes.cold", 8}, {"dual_variant.pool_peak_entries_live", 4}},
         {{"GetS", 4}, {"GetM", 4}, {"GrantS", 4}, {"GrantM", 4}, {"ProbeS", 4}, {"ProbeData", 4}, {"ProbeDone", 4},
          {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemWrite", 4}, {"MemData", 8}, {"MemAck", 4},
          {"total.coherence", 68}},
         {{"cache_to_directory", {24, 240, 256, 496}}, {"directory_to_cache", {20, 200, 512, 712}},
          {"directory_to_memory", {12, 120, 256, 376}}, {"memory_to_directory", {12, 120, 512, 632}}}}};
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // The README's pool after each record (slot = set * 2 + way) and demand searches.
    const std::vector<std::tuple<const char*, Config, std::vector<std::string>, std::uint64_t>> slots{
        {"pool-hash-regions", regions_modulo,
         {"0:R0 ", "0:R0 1:R400 ", "0:R800 1:R400 ", "0:R800 1:R0 "}, 4},
        {"pool-hash-regions", regions_hash,
         {"0:R0 ", "0:R0 6:R400 ", "0:R0 1:R800 6:R400 ", "0:R0 1:R800 6:R400 "}, 3},
        {"pool-hash-conflict", conflict_modulo,
         {"0:R0 ", "1:L0 ", "1:L0 8:R400 ", "0:L400 1:L0 ", "0:L400 1:L0 16:R800 ", "0:L400 1:L800 ",
          "0:L400 1:L800 24:Rc00 ", "0:Lc00 1:L800 ", "0:Lc00 1:L800 9:R400 "}, 9},
        {"pool-hash-conflict", conflict_hash,
         {"0:R0 ", "1:L0 ", "1:L0 8:R400 ", "1:L0 30:L400 ", "1:L0 16:R800 30:L400 ", "1:L0 9:L800 30:L400 ",
          "1:L0 9:L800 24:Rc00 30:L400 ", "1:L0 9:L800 22:Lc00 30:L400 ", "1:L0 9:L800 22:Lc00 30:L400 "}, 8}};
    for (const auto& run : slots) {
        const auto& config = std::get<1>(run);
        const auto context = std::string(std::get<0>(run)) + (config.dual_pool_index == PoolIndex::Hash ? ", hash" : ", modulo");
        std::ifstream file(std::string("workloads/tests/") + std::get<0>(run) + "-v1.trace");
        const auto records = parse_trace(file, config);
        CoherenceModel model(config);
        TableSearches line_searches, region_searches;
        for (const auto& record : records) {
            const auto step = model.apply(record);
            line_searches.demand += step.line_searches.demand;
            region_searches.demand += step.region_searches.demand;
            check(pool_slots(model.snapshot()) == std::get<2>(run).at(record.seq),
                  context + " seq " + std::to_string(record.seq) + ": pool " + pool_slots(model.snapshot()));
        }
        check(line_searches.demand == std::get<3>(run) && region_searches.demand == std::get<3>(run),
              context + ": demand searches " + std::to_string(line_searches.demand) + " / " +
                  std::to_string(region_searches.demand));
    }

    const auto two_tables = config_file("dual-default");
    for (const auto& item : {std::make_pair("pool-hash-regions", regions_hash),
                             std::make_pair("pool-hash-conflict", conflict_hash)}) {
        const auto trace = std::string("workloads/tests/") + item.first + "-v1.trace";
        check(lockstep(trace, two_tables, item.second, trace + ", hash against two tables", [](Counters&, Counters&) {}),
              trace + ": did not run");
    }
    const auto sets_modulo = with_pool(config_file("dual-default"), 8, 2);
    auto sets_hash = sets_modulo;
    sets_hash.dual_pool_index = PoolIndex::Hash;
    const std::string sets_trace = "workloads/tests/dual-variant-pool-sets-v1.trace";
    check(lockstep(sets_trace, sets_modulo, sets_hash, sets_trace + ", hash against modulo", [](Counters&, Counters&) {}),
          sets_trace + ": did not run");
    // Region G (0x1000) and G0's line entry share set 3 (slots 6 and 7) until
    // seq 7's split frees G; seq 8's region 0x4000 then takes way 0 beside G0.
    std::ifstream file(sets_trace);
    const auto records = parse_trace(file, sets_hash);
    CoherenceModel model(sets_hash);
    for (const auto& record : records) {
        model.apply(record);
        const auto& s = model.snapshot();
        if (record.seq == 4)
            check(s.dual_regions[6].valid && s.dual_regions[6].base == 0x1000 && s.directory[7].valid &&
                      s.directory[7].base == 0x1000, sets_trace + " seq 4: pool " + pool_slots(s));
        if (record.seq == 8)
            check(s.dual_regions[6].valid && s.dual_regions[6].base == 0x4000 && s.directory[7].valid &&
                      s.directory[7].base == 0x1000, sets_trace + " seq 8: pool " + pool_slots(s));
    }
}

// Hand-derived counts from workloads/tests/README.md (Region victim probe), made
// from the specification before the option was built: each trace under per_line
// and region, at R = 4 and R = 8 where the README lists both. The values differ
// only in the victim's replacement-cause ProbeI and ProbeDone, their bytes, and
// empty_probe_targets under silent. A masked ProbeI is 10 bytes at R = 4 and 11
// at R = 8; every other message is 10.
void region_probe_trace_replay() {
    using Value = RegionVictimProbe;
    const auto set = [](Config config, Value value, std::uint64_t region_lines) {
        config.region_victim_probe = value;
        config.region_lines = region_lines;
        return config;
    };
    const auto label = [](const std::string& base, Value value, std::uint64_t region_lines) {
        return base + (value == Value::Region ? ", region" : ", per_line") + ", R = " + std::to_string(region_lines);
    };
    auto two = config_file("dual-default");
    two.directory_region_entries = two.directory_region_ways = 2;
    auto silent = config_file("dual-silent");
    silent.directory_region_entries = silent.directory_region_ways = 2;
    const auto pool3 = with_pool(config_file("dual-default"), 3, 3);
    const auto pool2 = with_pool(config_file("dual-default"), 2, 2);
    std::vector<HandCount> cases;
    for (const auto value : {Value::PerLine, Value::Region})
        for (const std::uint64_t r : {4, 8}) {
            const bool region = value == Value::Region;
            // The R = 8 masked ProbeI's extra control byte, one per victim.
            const std::uint64_t mask_byte = region && r == 8 ? 1 : 0;
            cases.push_back(
                {"region-probe-simple", label("dual-small-e", value, r), set(config_file("dual-small-e"), value, r),
                 {{"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5},
                  {"memory_line_reads", 5}, {"memory_line_writes", 1}, {"invalidated_lines.directory_replacement", 4},
                  {"dirty_writeback_lines.directory_replacement", 1}, {"region_directory_evictions", 2},
                  {"peak_region_entries_live", 1}, {"data_miss_causes.cold", 4},
                  {"data_miss_causes.directory_replacement", 1}, {"owner_region_lookups", 2}},
                 {{"GetS", 4}, {"GetM", 1}, {"GrantM", 5}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5},
                  {"MemData", 5}, {"ProbeData", 1}, {"MemWrite", 1}, {"MemAck", 1},
                  {"ProbeI.directory_replacement", region ? 2u : 4u},
                  {"ProbeDone.directory_replacement", region ? 2u : 4u}, {"ProbeI", region ? 2u : 4u},
                  {"ProbeDone", region ? 2u : 4u}, {"total.coherence", 30}, {"total.directory_replacement", region ? 7u : 11u}},
                 {{"cache_to_directory", {region ? 13u : 15u, region ? 130u : 150u, 64, region ? 194u : 214u}},
                  {"directory_to_cache", {region ? 12u : 14u, (region ? 120u : 140u) + 2 * mask_byte, 320,
                                          (region ? 440u : 460u) + 2 * mask_byte}},
                  {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}});
            for (const auto& tables : {std::make_pair("dual-default, 2 region slots", two),
                                       std::make_pair("dual-default, 3-slot pool", pool3)}) {
                HandCount line_entry{
                    "region-probe-line-entry", label(tables.first, value, r), set(tables.second, value, r),
                    {{"read_ops", 8}, {"write_ops", 1}, {"cache_read_hits", 1}, {"cache_data_misses", 8},
                     {"directory_demand_lookups", 8}, {"memory_line_reads", 8}, {"memory_line_writes", 1},
                     {"downgraded_lines", 1}, {"invalidated_lines.directory_replacement", 4},
                     {"dirty_writeback_lines.directory_replacement", 1}, {"region_directory_evictions", 2},
                     {"peak_region_entries_live", 2}, {"peak_line_entries_live", 1}, {"split_line_allocations", 1},
                     {"split_owner_transfers", 1}, {"data_miss_causes.cold", 8}, {"owner_region_lookups", 3}},
                    {{"GetS", 7}, {"GetM", 1}, {"GrantS", 1}, {"GrantM", 7}, {"ProbeS", 1}, {"Commit", 8},
                     {"CommitAck", 8}, {"MemRead", 8}, {"MemData", 8}, {"ProbeData", 1}, {"MemWrite", 1}, {"MemAck", 1},
                     {"ProbeI.directory_replacement", region ? 2u : 4u},
                     {"ProbeDone.directory_replacement", region ? 2u : 4u}, {"ProbeI", region ? 2u : 4u},
                     {"ProbeDone", region ? 3u : 5u}, {"total.coherence", 50},
                     {"total.directory_replacement", region ? 7u : 11u}},
                    {{"cache_to_directory", {region ? 20u : 22u, region ? 200u : 220u, 64, region ? 264u : 284u}},
                     {"directory_to_cache", {region ? 19u : 21u, (region ? 190u : 210u) + 2 * mask_byte, 512,
                                             (region ? 702u : 722u) + 2 * mask_byte}},
                     {"directory_to_memory", {9, 90, 64, 154}}, {"memory_to_directory", {9, 90, 512, 602}}}};
                if (dual_pool(tables.second)) line_entry.counters["dual_variant.pool_peak_entries_live"] = 3;
                cases.push_back(line_entry);
            }
            cases.push_back(
                {"region-probe-pool-split", label("dual-default, 2-slot pool", value, r), set(pool2, value, r),
                 {{"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5},
                  {"memory_line_reads", 5}, {"memory_line_writes", 1}, {"downgraded_lines", 1},
                  {"invalidated_lines.split_replacement", 2}, {"dirty_writeback_lines.split_replacement", 1},
                  {"region_directory_evictions", 1}, {"peak_region_entries_live", 2}, {"peak_line_entries_live", 1},
                  {"split_line_allocations", 1}, {"split_owner_transfers", 1}, {"data_miss_causes.cold", 4},
                  {"data_miss_causes.split_replacement", 1}, {"owner_region_lookups", 1},
                  {"dual_variant.pool_peak_entries_live", 2}, {"dual_variant.region_entries_evicted_by_splits", 1}},
                 {{"GetS", 4}, {"GetM", 1}, {"GrantS", 1}, {"GrantM", 4}, {"ProbeS", 1}, {"Commit", 5},
                  {"CommitAck", 5}, {"MemRead", 5}, {"MemData", 5}, {"ProbeData", 1}, {"MemWrite", 1}, {"MemAck", 1},
                  {"ProbeI.split_replacement", region ? 1u : 2u}, {"ProbeDone.split_replacement", region ? 1u : 2u},
                  {"ProbeI", region ? 1u : 2u}, {"ProbeDone", region ? 2u : 3u}, {"total.coherence", 32},
                  {"total.split_replacement", region ? 5u : 7u}},
                 {{"cache_to_directory", {region ? 13u : 14u, region ? 130u : 140u, 64, region ? 194u : 204u}},
                  {"directory_to_cache", {region ? 12u : 13u, (region ? 120u : 130u) + mask_byte, 320,
                                          (region ? 440u : 450u) + mask_byte}},
                  {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}});
        }
    // Stale present bits under silent, R = 4 only: per_line counts an empty
    // target per stale bit, region one per victim whose owner holds no present line.
    for (const auto value : {Value::PerLine, Value::Region}) {
        const bool region = value == Value::Region;
        cases.push_back(
            {"region-probe-silent", label("dual-silent, 2 region slots", value, 4), set(silent, value, 4),
             {{"read_ops", 6}, {"cache_data_misses", 6}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
              {"silent_evictions", 3}, {"invalidated_lines.cache_replacement", 3},
              {"invalidated_lines.directory_replacement", 1}, {"empty_probe_targets", region ? 1u : 3u},
              {"region_directory_evictions", 2}, {"peak_region_entries_live", 2}, {"data_miss_causes.cold", 6},
              {"owner_region_lookups", 2}},
             {{"GetS", 6}, {"GrantM", 6}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemData", 6},
              {"ProbeI.directory_replacement", region ? 2u : 4u}, {"ProbeDone.directory_replacement", region ? 2u : 4u},
              {"ProbeI", region ? 2u : 4u}, {"ProbeDone", region ? 2u : 4u}, {"total.coherence", 36},
              {"total.directory_replacement", region ? 4u : 8u}},
             {{"cache_to_directory", {region ? 14u : 16u, region ? 140u : 160u, 0, region ? 140u : 160u}},
              {"directory_to_cache", {region ? 14u : 16u, region ? 140u : 160u, 384, region ? 524u : 544u}},
              {"directory_to_memory", {6, 60, 0, 60}}, {"memory_to_directory", {6, 60, 384, 444}}}});
    }
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // The README's seq 3 of the simple trace under region: one masked REGION
    // ProbeI of G to the CPU, flagged as a sweep, and one ProbeDone.
    const auto simple = set(config_file("dual-small-e"), Value::Region, 4);
    std::ifstream file("workloads/tests/region-probe-simple-v1.trace");
    const auto records = parse_trace(file, simple);
    CoherenceModel model(simple);
    for (const auto& record : records) {
        const auto step = model.apply(record);
        if (record.seq != 3) continue;
        std::vector<std::tuple<EventKind, std::uint64_t, bool>> probes;
        for (const auto& e : step.events)
            if ((e.kind == EventKind::ProbeI || e.kind == EventKind::ProbeDone) &&
                e.cause == Cause::DirectoryReplacement)
                probes.emplace_back(e.kind, e.line, e.sweep);
        check(probes == std::vector<std::tuple<EventKind, std::uint64_t, bool>>{
                            {EventKind::ProbeI, 0x1000, true}, {EventKind::ProbeDone, 0x1000, false}},
              "region-probe-simple seq 3: the victim's probe is not one masked ProbeI and one ProbeDone");
    }
}

// With region_victim_probe: region, every test trace and the generated
// random-tiny traces, on every dual config with two tables, lazy merge, the pool
// and (under notify) the non-inclusive filter, run side by side with per_line.
// After every record the read bytes, caches, memory, directory and every counter
// agree, misses included, but the replacement-cause ProbeI and ProbeDone, the
// cache-directory links that carry them and empty_probe_targets, whose message
// counts can only fall (docs/protocol.md, Dual region victim probe). The
// equality runs more than 100 times, and some runs send fewer ProbeI.
void region_probe_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) traces.push_back(path);
    // The values the option may change; their message counts may only fall.
    const auto may_fall = [](const std::string& path) {
        for (const char* prefix : {"traffic_by_opcode.ProbeI.directory_replacement.",
                                   "traffic_by_opcode.ProbeI.split_replacement.",
                                   "traffic_by_opcode.ProbeDone.directory_replacement.",
                                   "traffic_by_opcode.ProbeDone.split_replacement.",
                                   "traffic_by_link.cache_to_directory.", "traffic_by_link.directory_to_cache.",
                                   "empty_probe_targets"})
            if (path.compare(0, std::string(prefix).size(), prefix) == 0) return true;
        return false;
    };
    const auto same_tables = [](const ModelSnapshot& a, const ModelSnapshot& b) {
        if (a.directory.size() != b.directory.size() || a.dual_regions.size() != b.dual_regions.size()) return false;
        for (std::size_t i = 0; i < a.directory.size(); ++i) {
            const auto &p = a.directory[i], &q = b.directory[i];
            if (p.valid != q.valid || p.base != q.base || p.state != q.state || p.mask != q.mask) return false;
        }
        for (std::size_t i = 0; i < a.dual_regions.size(); ++i) {
            const auto &p = a.dual_regions[i], &q = b.dual_regions[i];
            if (p.valid != q.valid || p.base != q.base || p.owner != q.owner || p.presence != q.presence) return false;
        }
        return a.directory_replacement.next_way == b.directory_replacement.next_way &&
               a.directory_replacement.tree == b.directory_replacement.tree &&
               a.dual_region_replacement.next_way == b.dual_region_replacement.next_way &&
               a.dual_region_replacement.tree == b.dual_region_replacement.tree &&
               a.hidden_counters == b.hidden_counters && a.memory == b.memory;
    };
    std::uint64_t equal = 0, fewer = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : files("configs/dual", ".yml")) {
            std::ifstream config_file(config_path);
            const auto base = parse_config(config_file);
            auto hidden = base;
            hidden.hidden_filter_buckets = 4;
            std::vector<std::pair<std::string, Config>> variants{
                {"two tables", base}, {"merge", merge_on(base)}, {"pool", with_pool(base, 4, 2)},
                {"pool merge", merge_on(with_pool(base, 8, 4))}};
            if (base.clean_eviction == CleanEviction::Notify) variants.emplace_back("hidden", hidden);
            for (const auto& variant : variants) {
                const auto& off = variant.second;
                auto on = off;
                on.region_victim_probe = RegionVictimProbe::Region;
                const auto context = trace_path + " on " + config_path + ", " + variant.first;
                std::ifstream trace_file(trace_path);
                std::vector<TraceRecord> records;
                try {
                    records = parse_trace(trace_file, off);
                    replay(off, records);
                } catch (const std::exception&) {
                    continue; // Too many agents for the config, or a negative test.
                }
                CoherenceModel a(off), b(on);
                ByteScoreboard board(on);
                Metrics metrics_a(off), metrics_b(on);
                for (const auto& record : records) {
                    const auto at = context + " seq " + std::to_string(record.seq);
                    StepResult x, y;
                    try {
                        x = a.apply(record, false);
                        y = b.apply(record);
                        board.observe(record, y, b.snapshot(), true);
                    } catch (const std::exception& e) {
                        throw std::runtime_error(at + ": " + e.what());
                    }
                    metrics_a.observe(x);
                    metrics_b.observe(y);
                    check(x.read_bytes == y.read_bytes, at + ": read bytes differ");
                    check(same_caches(a.snapshot(), b.snapshot()), at + ": caches differ");
                    check(same_tables(a.snapshot(), b.snapshot()), at + ": directory or memory differs");
                    check(fields(metrics_a.counters()) == fields(metrics_b.counters()) &&
                              model_only_counter_values(metrics_a.model_only_counters()) ==
                                  model_only_counter_values(metrics_b.model_only_counters()),
                          at + ": counters differ");
                    const auto p = v4_counter_values(metrics_a.v4_counters());
                    const auto q = v4_counter_values(metrics_b.v4_counters());
                    for (std::size_t i = 0; i < p.size(); ++i) {
                        const bool count = p[i].first.size() > 9 &&
                                           p[i].first.compare(p[i].first.size() - 9, 9, ".messages") == 0;
                        if (!may_fall(p[i].first))
                            check(p[i].second == q[i].second, at + ": " + p[i].first + " differs");
                        else if (count || p[i].first == "empty_probe_targets")
                            check(q[i].second <= p[i].second, at + ": " + p[i].first + " grew");
                    }
                }
                ++equal;
                if (messages(metrics_b.v4_counters(), Opcode::ProbeI) < messages(metrics_a.v4_counters(), Opcode::ProbeI))
                    ++fewer;
            }
        }
    check(equal > 100 && fewer > 0,
          "region probe equality ran " + std::to_string(equal) + " times, " + std::to_string(fewer) + " with fewer ProbeI");
}

std::vector<std::string> split_on(const std::string& line, char separator);
std::size_t occurrences(const std::string& text, const std::string& word);

// Hand-derived counts from workloads/tests/README.md (Broadcast mode), made
// from the specification before the mode was built, on configs I to IV
// (configs/broadcast/).
void broadcast_trace_replay() {
    const auto one = config_file("broadcast-default"), two = config_file("broadcast-exclusive");
    const auto three = config_file("broadcast-forward"), four = config_file("broadcast-permission");
    auto two_silent = two;
    two_silent.clean_eviction = CleanEviction::Silent; // Ignored: broadcast drops every clean victim.
    std::map<std::string, std::uint64_t> basic{
        {"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 5}, {"memory_line_reads", 5},
        {"memory_line_writes", 1}, {"invalidated_lines.coherence", 1}, {"invalidated_lines.cache_replacement", 2},
        {"dirty_writeback_lines.cache_replacement", 1}, {"silent_evictions", 1}, {"empty_probe_targets", 8},
        {"data_miss_causes.cold", 5}, {"oracle_line_private_misses", 3}, {"oracle_region_private_misses", 2}};
    auto basic_exclusive = basic;
    basic_exclusive["downgraded_lines"] = 1;
    std::map<std::string, std::uint64_t> basic_messages{
        {"GetS", 4}, {"GetM", 1}, {"PutM", 1}, {"GrantS", 4}, {"GrantM", 1}, {"ReleaseAck", 1}, {"ProbeS", 8},
        {"ProbeI", 2}, {"ProbeDone", 10}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemWrite", 1},
        {"MemData", 5}, {"MemAck", 1}, {"total.coherence", 50}, {"total.cache_replacement", 4}};
    auto basic_exclusive_messages = basic_messages;
    basic_exclusive_messages["GrantS"] = 1;
    basic_exclusive_messages["GrantM"] = 4;
    const Links basic_links{{"cache_to_directory", {21, 210, 64, 274}}, {"directory_to_cache", {21, 210, 320, 530}},
                            {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}};
    std::map<std::string, std::uint64_t> holders{
        {"read_ops", 3}, {"write_ops", 3}, {"cache_data_misses", 4}, {"cache_permission_misses", 2},
        {"memory_line_reads", 6}, {"memory_line_writes", 2}, {"downgraded_lines", 1}, {"invalidated_lines.coherence", 3},
        {"dirty_writeback_lines.coherence", 2}, {"empty_probe_targets", 7}, {"data_miss_causes.cold", 2},
        {"data_miss_causes.coherence", 2}, {"permission_miss_causes.shared_grant", 1},
        {"permission_miss_causes.coherence", 1}, {"oracle_line_private_misses", 1},
        {"oracle_region_private_misses", 1}};
    auto holders_exclusive = holders, holders_forward = holders, holders_permission = holders;
    holders_exclusive.erase("permission_miss_causes.shared_grant");
    holders_exclusive["permission_miss_causes.sharer_present"] = 1;
    holders_exclusive["downgraded_lines"] = 2;
    holders_forward["memory_line_reads"] = 4;
    holders_forward["memory_line_writes"] = 1;
    holders_forward["dirty_writeback_lines.coherence"] = 1;
    holders_forward["forwarded_lines"] = 2;
    holders_permission["memory_line_reads"] = 4;
    holders_permission["permission_only_grants"] = 2;
    std::map<std::string, std::uint64_t> holders_messages{
        {"GetS", 3}, {"GetM", 3}, {"GrantS", 3}, {"GrantM", 3}, {"ProbeS", 6}, {"ProbeI", 6}, {"ProbeDone", 12},
        {"ProbeData", 2}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemData", 6}, {"MemWrite", 2},
        {"MemAck", 2}, {"total.coherence", 66}};
    auto holders_exclusive_messages = holders_messages;
    holders_exclusive_messages["GrantS"] = 2;
    holders_exclusive_messages["GrantM"] = 4;
    const std::map<std::string, std::uint64_t> holders_forward_messages{
        {"GetS", 3}, {"GetM", 3}, {"GrantS", 2}, {"GrantM", 2}, {"ProbeS", 6}, {"ProbeI", 6}, {"ProbeDone", 12},
        {"ProbeData", 1}, {"FwdData", 2}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 4}, {"MemData", 4},
        {"MemWrite", 1}, {"MemAck", 1}, {"total.coherence", 59}};
    auto holders_permission_messages = holders_messages;
    holders_permission_messages["GetM"] = 1;
    holders_permission_messages["Upgrade"] = 2;
    holders_permission_messages["MemRead"] = holders_permission_messages["MemData"] = 4;
    holders_permission_messages["total.coherence"] = 62;
    const Links holders_links{
        {"cache_to_directory", {26, 260, 128, 388}}, {"directory_to_cache", {24, 240, 384, 624}},
        {"directory_to_memory", {8, 80, 128, 208}}, {"memory_to_directory", {8, 80, 384, 464}}};
    const Links holders_forward_links{
        {"cache_to_directory", {25, 250, 64, 314}}, {"directory_to_cache", {22, 220, 256, 476}},
        {"cache_to_cache", {2, 20, 128, 148}}, {"directory_to_memory", {5, 50, 64, 114}},
        {"memory_to_directory", {5, 50, 256, 306}}};
    const Links holders_permission_links{
        {"cache_to_directory", {26, 260, 128, 388}}, {"directory_to_cache", {24, 240, 256, 496}},
        {"directory_to_memory", {6, 60, 128, 188}}, {"memory_to_directory", {6, 60, 256, 316}}};
    const std::map<std::string, std::uint64_t> silent{
        {"read_ops", 3}, {"write_ops", 1}, {"cache_write_hits", 1}, {"cache_data_misses", 3},
        {"memory_line_reads", 3}, {"invalidated_lines.cache_replacement", 1}, {"silent_evictions", 1},
        {"empty_probe_targets", 6}, {"data_miss_causes.cold", 3}, {"oracle_line_private_misses", 3},
        {"oracle_region_private_misses", 2}};
    const std::map<std::string, std::uint64_t> silent_messages{
        {"GetS", 3}, {"GrantM", 3}, {"ProbeS", 6}, {"ProbeDone", 6}, {"Commit", 3}, {"CommitAck", 3},
        {"MemRead", 3}, {"MemData", 3}, {"total.coherence", 30}};
    const Links silent_links{{"cache_to_directory", {12, 120, 0, 120}}, {"directory_to_cache", {12, 120, 192, 312}},
                             {"directory_to_memory", {3, 30, 0, 30}}, {"memory_to_directory", {3, 30, 192, 222}}};
    const std::vector<HandCount> cases{
        {"broadcast-basic", "I", one, basic, basic_messages, basic_links},
        {"broadcast-basic", "II", two, basic_exclusive, basic_exclusive_messages, basic_links},
        {"broadcast-holders", "I", one, holders, holders_messages, holders_links},
        {"broadcast-holders", "II", two, holders_exclusive, holders_exclusive_messages, holders_links},
        {"broadcast-holders", "III", three, holders_forward, holders_forward_messages, holders_forward_links},
        {"broadcast-holders", "IV", four, holders_permission, holders_permission_messages, holders_permission_links},
        {"broadcast-silent", "II", two, silent, silent_messages, silent_links},
        {"broadcast-silent", "II, silent", two_silent, silent, silent_messages, silent_links}};
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // The event log flags each ProbeDone held or empty: on basic under I, 2 and 8.
    std::ifstream trace_file("workloads/tests/broadcast-basic-v1.trace");
    std::ostringstream log;
    ReplayOptions options;
    options.event_log = &log;
    replay(one, parse_trace(trace_file, one), 1, options);
    CHECK(occurrences(log.str(), "\"flags\":[\"held\"]") == 2 && occurrences(log.str(), "\"flags\":[\"empty\"]") == 8);
    // The CXL traffic count is an input error with broadcast mode, which it does not support.
    ReplayOptions cxl;
    cxl.cxl_traffic = true;
    auto cxl_config = one;
    cxl_config.agent_count = 2;
    rejects<InputError>([&] { replay(cxl_config, {read(0, 0)}, 1, cxl); }, "CXL traffic requires line or dual mode");
}

// docs/protocol.md, Broadcast mode (Correctness), as decision 0018's
// equivalence test. Each line config runs with a table of one set per line of
// memory, so it evicts nothing, beside the same config in broadcast mode, in
// lockstep. Under notify, and under silent with read_grant: shared, every
// cache, read and memory is line mode's after each record, so the misses are
// too. Under notify, broadcast's ProbeI that find a copy equal line mode's
// ProbeI of cause coherence, and its ProbeS that find a copy are at least line
// mode's, equal when no line-mode GetS finds an S sharer, which line mode does
// not probe.
void broadcast_equivalence() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) traces.push_back(path);
    auto configs = files("configs/line", ".yml");
    configs.insert(configs.begin(), "configs/default.yml");
    std::uint64_t notify_runs = 0, silent_runs = 0, more_probe_s = 0, probes_found = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : configs) {
            std::ifstream config_file(config_path);
            auto line = parse_config(config_file);
            const bool notify = line.clean_eviction == CleanEviction::Notify;
            if (!notify && line.read_grant == ReadGrant::Exclusive) continue; // Not equivalent (protocol).
            line.directory_line_entries = line.memory_bytes / line.line_bytes;
            line.directory_line_ways = 1;
            auto broadcast = line;
            broadcast.mode = Mode::Broadcast;
            const auto context = trace_path + " on " + config_path;
            std::ifstream trace_file(trace_path);
            std::vector<TraceRecord> records;
            try {
                validate_config(broadcast);
                records = parse_trace(trace_file, line);
                replay(line, records);
            } catch (const std::exception&) {
                continue; // A directory option, too many agents for the config, or a negative test.
            }
            CoherenceModel a(line), b(broadcast);
            std::uint64_t line_probe_s = 0, line_probe_i = 0, found_probe_s = 0, found_probe_i = 0, evictions = 0;
            bool s_sharer = false;
            for (const auto& record : records) {
                const auto at = context + " seq " + std::to_string(record.seq);
                StepResult x, y;
                try {
                    x = a.apply(record);
                    y = b.apply(record);
                } catch (const std::exception& e) {
                    throw std::runtime_error(at + ": " + e.what());
                }
                // A hardware-mode HANDOFF has no events.
                check(x.events.empty() == y.events.empty() &&
                          (x.events.empty() || x.events.front().kind == y.events.front().kind),
                      at + ": cache outcome differs");
                check(x.read_bytes == y.read_bytes, at + ": read bytes differ");
                check(same_caches(a.snapshot(), b.snapshot()), at + ": caches differ");
                check(a.snapshot().memory == b.snapshot().memory, at + ": memory differs");
                for (const auto& e : x.events) {
                    evictions += e.kind == EventKind::DirectoryEvict;
                    if (e.cause != Cause::Coherence) continue;
                    line_probe_s += e.kind == EventKind::ProbeS;
                    line_probe_i += e.kind == EventKind::ProbeI;
                    if (e.kind == EventKind::GetS && e.found_entry && e.found_entry->state == DirectoryState::S &&
                        (e.found_entry->mask & ~(std::uint32_t{1} << e.agent)) != 0)
                        s_sharer = true;
                }
                // A ProbeDone follows the events of its probe, so the latest probe is its own.
                EventKind probe = EventKind::ProbeS;
                for (const auto& e : y.events) {
                    if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI) probe = e.kind;
                    if (e.kind == EventKind::ProbeDone && !e.empty_probe)
                        ++(probe == EventKind::ProbeS ? found_probe_s : found_probe_i);
                }
            }
            check(evictions == 0, context + ": line mode evicted a directory entry");
            if (notify) {
                const auto counts = " ProbeS " + std::to_string(found_probe_s) + " / " + std::to_string(line_probe_s) +
                                    ", ProbeI " + std::to_string(found_probe_i) + " / " + std::to_string(line_probe_i);
                check(found_probe_i == line_probe_i, context + ": probes that find a copy," + counts);
                check(s_sharer ? found_probe_s >= line_probe_s : found_probe_s == line_probe_s,
                      context + ": probes that find a copy," + counts);
                more_probe_s += found_probe_s > line_probe_s;
                probes_found += found_probe_s + found_probe_i;
                ++notify_runs;
            } else {
                ++silent_runs;
            }
        }
    check(notify_runs > 100 && silent_runs > 10 && more_probe_s > 0 && probes_found > 0,
          "broadcast equivalence ran " + std::to_string(notify_runs) + " notify and " + std::to_string(silent_runs) +
              " silent runs, " + std::to_string(more_probe_s) + " with more ProbeS");
}

// A config file with the owner bypass (4 tags in 4 ways) and the resync on.
Config resync_config(const std::string& name) {
    auto config = bypass_config(name);
    config.bypass_resync = BypassResync::HeldMask;
    return config;
}

std::size_t held_mask_done(const StepResult& step) {
    return static_cast<std::size_t>(std::count_if(step.events.begin(), step.events.end(), [](const Event& e) {
        return e.kind == EventKind::ProbeDone && e.held_mask;
    }));
}

bool frees_region(const StepResult& step) {
    return std::any_of(step.events.begin(), step.events.end(), [](const Event& e) {
        return e.kind == EventKind::DirectoryFree && e.table == DirectoryTable::Region;
    });
}

// Hand-derived counts from workloads/tests/README.md (Probe filters, the five
// resync traces), made from the specification, the first four before the model
// had the resync.
void resync_trace_replay() {
    using Case = HandCount;
    auto held16 = resync_config("dual-default");
    held16.region_lines = 16;
    auto only = resync_config("dual-default");
    only.cpu_cache_lines = only.cache_ways = 2;
    auto stale = only;
    stale.accel_cache_lines = 2;
    const Counts held{
        {"read_ops", 4}, {"write_ops", 4}, {"cache_read_hits", 1}, {"cache_data_misses", 7},
        {"directory_demand_lookups", 5}, {"memory_line_reads", 7}, {"memory_line_writes", 2}, {"downgraded_lines", 2},
        {"dirty_writeback_lines.coherence", 2}, {"invalidated_lines.coherence", 1}, {"split_line_allocations", 4},
        {"split_owner_transfers", 2}, {"data_miss_causes.cold", 7}, {"peak_line_entries_live", 4},
        {"peak_region_entries_live", 1}, {"bypass.bypassed_misses", 2}, {"bypass.bypass_grants", 1},
        {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 1}};
    const Counts held_messages{
        {"GetS", 2}, {"GetM", 3}, {"GrantS", 2}, {"GrantM", 3}, {"ProbeS", 2}, {"ProbeI", 1}, {"ProbeData", 2},
        {"ProbeDone", 3}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 7}, {"MemWrite", 2}, {"MemData", 7},
        {"MemAck", 2}, {"total.coherence", 46}};
    const Links held_links{{"cache_to_directory", {15, 150, 128, 278}}, {"directory_to_cache", {13, 130, 320, 450}},
                           {"directory_to_memory", {9, 90, 128, 218}}, {"memory_to_directory", {9, 90, 448, 538}}};
    // The held mask's ProbeDone at R = 16: ceil((70 + 4 + 16) / 8) = 12 bytes, not 10.
    auto held16_links = held_links;
    held16_links["cache_to_directory"] = {15, 152, 128, 280};
    const std::vector<Case> cases{
        {"probe-filter-resync-held", "dual-default", resync_config("dual-default"), held, held_messages, held_links},
        {"probe-filter-resync-held", "dual-forward", resync_config("dual-forward"),
         with(held, {{"memory_line_reads", 5}, {"forwarded_lines", 2}}),
         {{"GetS", 2}, {"GetM", 3}, {"GrantM", 3}, {"ProbeS", 2}, {"ProbeI", 1}, {"ProbeData", 2}, {"ProbeDone", 3},
          {"FwdData", 2}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemWrite", 2}, {"MemData", 5},
          {"MemAck", 2}, {"total.coherence", 42}},
         {{"cache_to_directory", {15, 150, 128, 278}}, {"directory_to_cache", {11, 110, 192, 302}},
          {"cache_to_cache", {2, 20, 128, 148}}, {"directory_to_memory", {7, 70, 128, 198}},
          {"memory_to_directory", {7, 70, 320, 390}}}},
        {"probe-filter-resync-held", "dual-default, R = 16", held16, held, held_messages, held16_links},
        {"probe-filter-resync-only", "dual-default, 2-line CPU cache", only,
         {{"read_ops", 5}, {"write_ops", 4}, {"cache_data_misses", 9}, {"directory_demand_lookups", 8},
          {"memory_line_reads", 9}, {"directory_release_lookups", 1}, {"memory_line_writes", 2},
          {"downgraded_lines", 1}, {"invalidated_lines.coherence", 1}, {"invalidated_lines.cache_replacement", 1},
          {"dirty_writeback_lines.coherence", 1}, {"dirty_writeback_lines.cache_replacement", 1},
          {"split_line_allocations", 3}, {"split_owner_transfers", 1}, {"owner_region_lookups", 1},
          {"data_miss_causes.cold", 8}, {"data_miss_causes.cache_replacement", 1}, {"peak_line_entries_live", 3},
          {"peak_region_entries_live", 2}, {"bypass.bypassed_misses", 1}, {"bypass.bypass_grants", 2},
          {"bypass.bypass_grants_refused", 2}, {"bypass.bypass_revocations.split", 2},
          {"bypass.bypass_stale_probes", 1}},
         {{"GetS", 5}, {"GetM", 3}, {"PutM", 1}, {"GrantS", 2}, {"GrantM", 6}, {"ReleaseAck", 1}, {"ProbeS", 1},
          {"ProbeI", 1}, {"ProbeData", 1}, {"ProbeDone", 2}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 9},
          {"MemWrite", 2}, {"MemData", 9}, {"MemAck", 2}, {"total.coherence", 57}, {"total.cache_replacement", 4}},
         {{"cache_to_directory", {20, 200, 128, 328}}, {"directory_to_cache", {19, 190, 512, 702}},
          {"directory_to_memory", {11, 110, 128, 238}}, {"memory_to_directory", {11, 110, 576, 686}}}},
        {"probe-filter-resync-silent", "dual-silent", resync_config("dual-silent"),
         {{"read_ops", 6}, {"write_ops", 2}, {"cache_data_misses", 7}, {"cache_permission_misses", 1},
          {"directory_demand_lookups", 6}, {"memory_line_reads", 8}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"silent_evictions", 3},
          {"invalidated_lines.cache_replacement", 3}, {"split_line_allocations", 2}, {"split_owner_transfers", 1},
          {"empty_probe_targets", 1}, {"data_miss_causes.cold", 7}, {"permission_miss_causes.shared_grant", 1},
          {"peak_line_entries_live", 2}, {"peak_region_entries_live", 2}, {"bypass.bypassed_misses", 2},
          {"bypass.bypass_grants", 2}, {"bypass.bypass_grants_refused", 1}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_stale_probes", 1}},
         {{"GetS", 4}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 4}, {"ProbeS", 2}, {"ProbeData", 1}, {"ProbeDone", 2},
          {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 8}, {"MemWrite", 1}, {"MemData", 8}, {"MemAck", 1},
          {"total.coherence", 47}},
         {{"cache_to_directory", {15, 150, 64, 214}}, {"directory_to_cache", {14, 140, 384, 524}},
          {"directory_to_memory", {9, 90, 64, 154}}, {"memory_to_directory", {9, 90, 512, 602}}}},
        {"probe-filter-resync-exclusive", "dual-exclusive", resync_config("dual-exclusive"),
         {{"read_ops", 3}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_write_hits", 1},
          {"cache_data_misses", 3}, {"cache_permission_misses", 1}, {"directory_demand_lookups", 4},
          {"memory_line_reads", 4}, {"empty_probe_targets", 1}, {"split_line_allocations", 2},
          {"data_miss_causes.cold", 3}, {"permission_miss_causes.sharer_present", 1}, {"peak_line_entries_live", 2},
          {"peak_region_entries_live", 1}, {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1},
          {"bypass.bypass_stale_probes", 1}},
         {{"GetS", 2}, {"GetM", 2}, {"GrantS", 1}, {"GrantM", 3}, {"ProbeS", 1}, {"ProbeDone", 1}, {"Commit", 4},
          {"CommitAck", 4}, {"MemRead", 4}, {"MemData", 4}, {"total.coherence", 26}},
         {{"cache_to_directory", {9, 90, 0, 90}}, {"directory_to_cache", {9, 90, 256, 346}},
          {"directory_to_memory", {4, 40, 0, 40}}, {"memory_to_directory", {4, 40, 256, 296}}}},
        // Seq 8's revoke probe of G1 counts once: seq 1's split left no stale owner.
        {"probe-filter-resync-stale", "dual-default, 2-line caches", stale,
         {{"read_ops", 9}, {"cache_data_misses", 9}, {"directory_demand_lookups", 6}, {"memory_line_reads", 9},
          {"directory_release_lookups", 5}, {"invalidated_lines.cache_replacement", 5}, {"downgraded_lines", 1},
          {"split_line_allocations", 2}, {"empty_probe_targets", 1}, {"data_miss_causes.cold", 8},
          {"data_miss_causes.cache_replacement", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 3},
          {"bypass.bypassed_misses", 3}, {"bypass.bypass_grants", 4}, {"bypass.bypass_revocations.split", 2},
          {"bypass.bypass_stale_probes", 2}, {"bypass.bypass_unseen_releases", 1}},
         {{"GetS", 6}, {"PutS", 5}, {"GrantS", 2}, {"GrantM", 4}, {"ReleaseAck", 5}, {"ProbeS", 2}, {"ProbeDone", 2},
          {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 9}, {"MemData", 9}, {"total.coherence", 46},
          {"total.cache_replacement", 10}},
         {{"cache_to_directory", {19, 190, 0, 190}}, {"directory_to_cache", {19, 190, 384, 574}},
          {"directory_to_memory", {9, 90, 0, 90}}, {"memory_to_directory", {9, 90, 576, 666}}}},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // Where the README places each revoke ProbeDone, its mask, and each free.
    const auto steps_held = trace_steps(resync_config("dual-default"), "probe-filter-resync-held");
    for (std::size_t seq = 0; seq < steps_held.size(); ++seq)
        CHECK(held_mask_done(steps_held[seq]) == (seq == 3 ? 1U : 0U) && frees_region(steps_held[seq]) == (seq == 6));
    CHECK(agent_lines(steps_held[4], EventKind::ProbeI).empty()); // G is none: G3's split probes nobody.
    const auto steps_only = trace_steps(only, "probe-filter-resync-only");
    for (const std::size_t seq : {3, 6})
        CHECK(held_mask_done(steps_only[seq]) == 1 && frees_region(steps_only[seq]));
    const auto steps_silent = trace_steps(resync_config("dual-silent"), "probe-filter-resync-silent");
    const auto& revoke = steps_silent[4];
    const auto done = std::find_if(revoke.events.begin(), revoke.events.end(),
                                   [](const Event& e) { return e.kind == EventKind::ProbeDone; });
    CHECK(done != revoke.events.end() && done->held_mask && done->empty_probe && frees_region(revoke));

    // The event log names the held mask among the ProbeDone's flags.
    std::ifstream trace_file("workloads/tests/probe-filter-resync-held-v1.trace");
    const auto config = resync_config("dual-default");
    std::ostringstream log;
    ReplayOptions options;
    options.event_log = &log;
    replay(config, parse_trace(trace_file, config), 1, options);
    const auto lines = split_on(log.str(), '\n');
    CHECK(lines.size() == 8 && occurrences(lines[3], "\"held_mask\"") == 1 && occurrences(log.str(), "held_mask") == 1);
    CHECK(lines[3].find("\"opcode\":\"ProbeDone\",\"source\":0,\"destination\":2,\"address\":64,\"scope\":\"line\","
                        "\"cause\":\"coherence\",\"payload_bytes\":0,\"transaction\":[1,0],\"flags\":[\"held_mask\"]") !=
          std::string::npos);
}

// With the resync under notify, every line entry's mask and every set presence
// bit name only agents that hold the line: no split leaves a stale owner.
void check_exact_registration(const ModelSnapshot& s, std::uint64_t line_bytes, const std::string& at) {
    std::map<std::uint64_t, std::uint32_t> holders;
    for (std::uint32_t agent = 0; agent < s.caches.size(); ++agent)
        for (const auto& slot : s.caches[agent].slots)
            if (slot.state != CacheState::I) holders[slot.line] |= std::uint32_t{1} << agent;
    for (const auto& entry : s.directory)
        if (entry.valid) check(entry.mask == holders[entry.base], at + ": a line entry names a non-holder");
    for (const auto& region : s.dual_regions)
        if (region.valid)
            for (std::size_t offset = 0; offset < region.presence.size(); ++offset)
                if (region.presence[offset])
                    check((holders[region.base + offset * line_bytes] >> region.owner) & 1,
                          at + ": a presence bit names a non-holder");
}

// Resync properties (docs/protocol.md, Resync at revocation and Filter
// invariants) on every test trace and the generated random traces
// (DGC_REPLAY_TEST_TRACES), on every dual config with 2 tags in 2 ways, alone,
// with lazy merge, with the pool, and with both:
// - each record is applied with the resync off and on: read bytes agree, and
//   the resync run passes the invariants (no entry revoked) and the full
//   scoreboard after every record;
// - each revocation by a split sends exactly one held-mask ProbeDone;
// - under notify, registration is exact after every record, and every empty
//   probe but a sweep is a revoke probe;
// - a run whose splits revoke nothing equals the resync-off run.
// Summed over the generated traces, splits revoke, some resync frees its
// entry, and the equality runs more than 100 times.
void resync_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    std::uint64_t passed = 0, equal = 0, revocations = 0, frees = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : files("configs/dual", ".yml")) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            auto base = parse_config(config_file);
            base.owner_bypass_entries = base.owner_bypass_ways = 2;
            const auto context = trace_path + " on " + config_path;
            std::vector<TraceRecord> records;
            try {
                records = parse_trace(trace_file, base);
                replay(base, records);
            } catch (const std::exception&) {
                continue; // Too many agents for the config, or a negative test.
            }
            const std::vector<std::pair<std::string, Config>> variants{
                {"alone", base}, {"merge", merge_on(base)}, {"pool", with_pool(base, 4, 2)},
                {"both", merge_on(with_pool(base, 8, 4))}};
            for (const auto& variant : variants) {
                const auto& off = variant.second;
                auto on = off;
                on.bypass_resync = BypassResync::HeldMask;
                const auto at = context + ", " + variant.first;
                const bool notify = on.clean_eviction == CleanEviction::Notify;
                CoherenceModel off_model(off), on_model(on);
                ByteScoreboard board(on);
                Metrics metrics(on);
                std::uint64_t held_dones = 0, resync_frees = 0;
                for (const auto& record : records) {
                    const auto step_at = at + " seq " + std::to_string(record.seq);
                    const auto expected = off_model.apply(record, false);
                    StepResult result;
                    try {
                        result = on_model.apply(record, false);
                        board.observe(record, result, on_model.snapshot(), true);
                        metrics.observe(result);
                    } catch (const std::exception& e) {
                        throw std::runtime_error(step_at + ": " + e.what());
                    }
                    check(result.read_bytes == expected.read_bytes, step_at + ": read bytes differ");
                    const auto held = held_mask_done(result);
                    held_dones += held;
                    if (held != 0 && frees_region(result)) ++resync_frees;
                    if (!notify) continue;
                    check_exact_registration(on_model.snapshot(), on.line_bytes, step_at);
                    bool sweep = false;
                    for (const auto& e : result.events) {
                        if (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI) sweep = e.sweep;
                        if (e.kind == EventKind::ProbeDone && e.empty_probe && !sweep)
                            check(e.held_mask, step_at + ": an empty probe that is not a revoke probe");
                    }
                }
                const ReplayResult run{metrics.counters(), metrics.v4_counters(), records.size(), on_model.snapshot(),
                                       metrics.model_only_counters()};
                check_traffic_totals(on, run, at);
                const auto& b = run.model_only_counters->bypass;
                check(held_dones == b.bypass_revocations.split, at + ": one held mask per revocation by a split");
                ++passed;
                if (b.bypass_revocations.split == 0) {
                    check(lockstep(trace_path, off, on, at + " against the resync off", [](Counters&, Counters&) {}),
                          at + ": resync equality did not run");
                    ++equal;
                }
                if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                revocations += b.bypass_revocations.split;
                frees += resync_frees;
            }
        }
    check(passed > 1000 && equal > 100 && revocations > 0 && frees > 0,
          "too few runs: " + std::to_string(passed) + " passed, " + std::to_string(equal) + " equalities, " +
              std::to_string(revocations) + " generated revocations, " + std::to_string(frees) + " resync frees");
}

// The split-filter trace's config (workloads/tests/README.md, Recently-split
// filter): dual-small-e with a one-slot line table, 4 tags in 4 ways and an
// 8-bit filter of 2 hashes with the given period.
Config split_filter_config(std::uint64_t period) {
    auto config = bypass_config("dual-small-e");
    config.directory_line_entries = config.directory_line_ways = 1;
    config.split_filter_bits = 8;
    config.split_filter_period = period;
    return config;
}

std::size_t event_count(const StepResult& step, EventKind kind) {
    return static_cast<std::size_t>(std::count_if(step.events.begin(), step.events.end(),
                                                  [&](const Event& e) { return e.kind == kind; }));
}

// Hand-derived counts from workloads/tests/README.md (Probe filters, the
// split-filter trace and the three insert-rule traces), made from the
// specification (the split-filter trace before the model had the filter), each
// with the filter on and off and the split-filter trace at periods 6, 7 and 5;
// then directed checks of the re-grant, the hash count, period 1 and the resync.
void split_filter_trace_replay() {
    using Case = HandCount;
    const Counts period6{
        {"read_ops", 8}, {"write_ops", 3}, {"cache_read_hits", 1}, {"cache_data_misses", 10},
        {"directory_demand_lookups", 7}, {"memory_line_reads", 10}, {"memory_line_writes", 2},
        {"downgraded_lines", 2}, {"dirty_writeback_lines.coherence", 2},
        {"invalidated_lines.directory_replacement", 4}, {"invalidated_lines.split_replacement", 2},
        {"line_directory_evictions", 1}, {"region_directory_evictions", 4}, {"split_line_allocations", 2},
        {"data_miss_causes.cold", 7}, {"data_miss_causes.directory_replacement", 2},
        {"data_miss_causes.split_replacement", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1},
        {"bypass.bypassed_misses", 3}, {"bypass.bypass_grants", 3}, {"bypass.bypass_grants_refused", 1},
        {"bypass.bypass_grants_filtered", 1}, {"bypass.bypass_revocations.split", 2},
        {"bypass.bypass_stale_probes", 2}, {"bypass.bypass_sweep_probes", 2}};
    const Counts messages6{
        {"GetS", 7}, {"GrantS", 2}, {"GrantM", 5}, {"ProbeS", 2}, {"ProbeI", 6}, {"ProbeData", 2}, {"ProbeDone", 8},
        {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 10}, {"MemWrite", 2}, {"MemData", 10}, {"MemAck", 2},
        {"total.coherence", 58}, {"total.directory_replacement", 8}, {"total.split_replacement", 4}};
    const Links links6{{"cache_to_directory", {24, 240, 128, 368}}, {"directory_to_cache", {22, 220, 448, 668}},
                       {"directory_to_memory", {12, 120, 128, 248}}, {"memory_to_directory", {12, 120, 640, 760}}};
    auto links7 = links6;
    links7["cache_to_directory"] = {26, 260, 128, 388};
    links7["directory_to_cache"] = {24, 240, 512, 752};
    const auto filter_off = [](Config config) {
        config.split_filter_bits = 0;
        return config;
    };
    // The insert-rule traces: no GetS split here finds its owner holding the
    // target, so every one leaves a stale owner whose line-entry victim's ProbeI
    // is empty and stale too.
    const Counts nonrevoking{
        {"read_ops", 6}, {"cache_data_misses", 6}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
        {"invalidated_lines.directory_replacement", 2}, {"invalidated_lines.split_replacement", 2},
        {"line_directory_evictions", 2}, {"region_directory_evictions", 2}, {"split_line_allocations", 3},
        {"empty_probe_targets", 5}, {"data_miss_causes.cold", 5}, {"data_miss_causes.directory_replacement", 1},
        {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"bypass.bypass_grants", 3},
        {"bypass.bypass_revocations.split", 2}, {"bypass.bypass_stale_probes", 5}, {"bypass.bypass_sweep_probes", 2}};
    const Counts nonrevoking_messages{
        {"GetS", 6}, {"GrantS", 3}, {"GrantM", 3}, {"ProbeS", 3}, {"ProbeI", 6}, {"ProbeDone", 9}, {"Commit", 6},
        {"CommitAck", 6}, {"MemRead", 6}, {"MemData", 6}, {"total.coherence", 42}, {"total.directory_replacement", 4},
        {"total.split_replacement", 8}};
    const Links nonrevoking_links{
        {"cache_to_directory", {21, 210, 0, 210}}, {"directory_to_cache", {21, 210, 384, 594}},
        {"directory_to_memory", {6, 60, 0, 60}}, {"memory_to_directory", {6, 60, 384, 444}}};
    const Counts insert_order{
        {"read_ops", 7}, {"cache_data_misses", 7}, {"directory_demand_lookups", 7}, {"memory_line_reads", 7},
        {"invalidated_lines.directory_replacement", 3}, {"invalidated_lines.split_replacement", 2},
        {"line_directory_evictions", 2}, {"region_directory_evictions", 3}, {"split_line_allocations", 3},
        {"empty_probe_targets", 5}, {"data_miss_causes.cold", 4}, {"data_miss_causes.directory_replacement", 2},
        {"data_miss_causes.split_replacement", 1}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1},
        {"bypass.bypass_grants", 3}, {"bypass.bypass_grants_filtered", 1}, {"bypass.bypass_revocations.split", 3},
        {"bypass.bypass_stale_probes", 5}, {"bypass.bypass_sweep_probes", 3}};
    const Counts insert_order_messages{
        {"GetS", 7}, {"GrantS", 3}, {"GrantM", 4}, {"ProbeS", 3}, {"ProbeI", 7}, {"ProbeDone", 10}, {"Commit", 7},
        {"CommitAck", 7}, {"MemRead", 7}, {"MemData", 7}, {"total.coherence", 48}, {"total.directory_replacement", 6},
        {"total.split_replacement", 8}};
    const Links insert_order_links{
        {"cache_to_directory", {24, 240, 0, 240}}, {"directory_to_cache", {24, 240, 448, 688}},
        {"directory_to_memory", {7, 70, 0, 70}}, {"memory_to_directory", {7, 70, 448, 518}}};
    const Counts sweep{
        {"read_ops", 3}, {"cache_data_misses", 3}, {"directory_demand_lookups", 3}, {"memory_line_reads", 3},
        {"invalidated_lines.directory_replacement", 2}, {"region_directory_evictions", 2},
        {"data_miss_causes.cold", 2}, {"data_miss_causes.directory_replacement", 1}, {"peak_region_entries_live", 1},
        {"bypass.bypass_grants", 3}, {"bypass.bypass_revocations.region_replacement", 2},
        {"bypass.bypass_sweep_probes", 2}};
    const Counts sweep_messages{
        {"GetS", 3}, {"GrantM", 3}, {"ProbeI", 2}, {"ProbeDone", 2}, {"Commit", 3}, {"CommitAck", 3}, {"MemRead", 3},
        {"MemData", 3}, {"total.coherence", 18}, {"total.directory_replacement", 4}};
    const Links sweep_links{{"cache_to_directory", {8, 80, 0, 80}}, {"directory_to_cache", {8, 80, 192, 272}},
                            {"directory_to_memory", {3, 30, 0, 30}}, {"memory_to_directory", {3, 30, 192, 222}}};
    const std::vector<Case> cases{
        {"probe-filter-split-filter", "period 6", split_filter_config(6), period6, messages6, links6},
        {"probe-filter-split-filter", "period 7", split_filter_config(7),
         with(period6, {{"directory_demand_lookups", 8}, {"owner_region_lookups", 1}, {"bypass.bypassed_misses", 2},
                        {"bypass.bypass_grants", 2}, {"bypass.bypass_grants_filtered", 2}}),
         with(messages6, {{"GetM", 1}, {"GrantM", 6}, {"Commit", 8}, {"CommitAck", 8}, {"total.coherence", 62}}),
         links7},
        {"probe-filter-split-filter", "period 5", split_filter_config(5), period6, messages6, links6},
        {"probe-filter-split-filter", "filter off", filter_off(split_filter_config(6)),
         with(period6, {{"bypass.bypass_grants", 4}, {"bypass.bypass_grants_filtered", 0},
                        {"bypass.bypass_revocations.region_replacement", 1}, {"bypass.bypass_sweep_probes", 3}}),
         messages6, links6},
        {"probe-filter-split-nonrevoking", "period 3", split_filter_config(3), nonrevoking, nonrevoking_messages,
         nonrevoking_links},
        {"probe-filter-split-nonrevoking", "period 3, filter off", filter_off(split_filter_config(3)), nonrevoking,
         nonrevoking_messages, nonrevoking_links},
        {"probe-filter-split-insert-order", "period 4", split_filter_config(4), insert_order, insert_order_messages,
         insert_order_links},
        {"probe-filter-split-insert-order", "period 4, filter off", filter_off(split_filter_config(4)),
         with(insert_order, {{"bypass.bypass_grants", 4}, {"bypass.bypass_grants_filtered", 0}}),
         insert_order_messages, insert_order_links},
        {"probe-filter-split-sweep", "period 100", split_filter_config(100), sweep, sweep_messages, sweep_links},
        {"probe-filter-split-sweep", "period 100, filter off", filter_off(split_filter_config(100)), sweep,
         sweep_messages, sweep_links},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // Which record grants, refuses or filters, and the filter after each record.
    for (const std::uint64_t period : {6, 7}) {
        const auto config = split_filter_config(period);
        std::ifstream file("workloads/tests/probe-filter-split-filter-v1.trace");
        CoherenceModel model(config);
        const std::vector<bool> none(8), g{true, false, false, false, false, false, false, true},
            g_and_h{true, true, false, false, true, false, false, true};
        for (const auto& record : parse_trace(file, config)) {
            const auto step = model.apply(record);
            const auto seq = record.seq;
            const bool filtered = seq == 6 || (period == 7 && seq == 8);
            CHECK(event_count(step, EventKind::BypassGrantFiltered) == (filtered ? 1U : 0U));
            CHECK(event_count(step, EventKind::BypassGrantRefused) == (seq == 7 ? 1U : 0U));
            CHECK(event_count(step, EventKind::BypassGrant) ==
                  (seq == 0 || seq == 3 || (period == 6 && seq == 8) ? 1U : 0U));
            const auto& filter = model.snapshot().split_filter;
            if (seq == 2) CHECK(filter == g);
            if (seq == 5 || seq == 6) CHECK(filter == g_and_h);
            if (seq == 7) CHECK(filter == (period == 6 ? none : g_and_h));
            if (seq == 7) CHECK(model.snapshot().split_filter_commits == (period == 6 ? 0U : 6U));
            if (seq == 8) CHECK(filter == none && model.snapshot().split_filter_commits == (period == 6 ? 1U : 0U));
        }
    }

    // One tag per agent. Regions 0, 5 and 10 (line numbers 0, 20, 40) share
    // bucket 0 under hash 0 of 8 bits; under hash 1 they take 0, 7 and 2.
    // The CPU's grant on region 0 loses its tag to region 5's, a split revokes
    // region 5, the CPU's miss in region 0 re-grants it, and the accelerator
    // allocates region 10.
    const std::vector<TraceRecord> records{read(0, 0, 0x0), read(1, 0, 0x500), read(2, 1, 0x540),
                                           read(3, 0, 0x40), read(4, 1, 0xa00)};
    const auto directed = [&](std::uint64_t hashes, std::uint64_t period, bool resync) {
        auto config = bypass_config("dual-default", 1, 1);
        config.split_filter_bits = 8;
        config.filter_hashes = hashes;
        config.split_filter_period = period;
        if (resync) config.bypass_resync = BypassResync::HeldMask;
        CoherenceModel model(config);
        std::vector<StepResult> steps;
        for (const auto& record : records) steps.push_back(model.apply(record));
        // A re-grant of a granted entry is never tested, though region 5's bucket 0 is set.
        CHECK(event_count(steps[3], EventKind::BypassGrant) == 1 &&
              event_count(steps[3], EventKind::BypassGrantFiltered) == 0);
        return event_count(steps[4], EventKind::BypassGrantFiltered) == 1 &&
               event_count(steps[4], EventKind::BypassGrant) == 0;
    };
    CHECK(directed(1, 100, false));  // A false positive of the one hash.
    CHECK(!directed(2, 100, false)); // Hash 1 tells regions 5 and 10 apart.
    CHECK(!directed(1, 1, false));   // Period 1: record 3's Commit cleared the filter.
    CHECK(directed(1, 100, true));   // The resync's split inserts too.
}

// Recently-split filter properties (docs/protocol.md, Recently-split filter)
// on every test trace and the generated random traces (DGC_REPLAY_TEST_TRACES),
// on every dual config with 2 tags in 2 ways, alone, with lazy merge and with
// a 4-slot 2-way pool, with an 8-bit filter of one hash and period 16, and with
// both merge and an 8-slot 4-way pool, with a 16-bit filter of two hashes and
// period 8; each without and with the resync:
// - each record is applied with the filter off and on: read bytes agree, and
//   the filter run passes the invariants and the full scoreboard after every
//   record;
// - no record both grants and filters, and a filtered allocation is a
//   "Neither" one whose line-table searches passed;
// - a run that filters no grant equals the filter-off run after every record.
// Summed over the generated traces, grants are filtered and the equality runs
// more than 100 times.
void split_filter_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    std::uint64_t passed = 0, equal = 0, filtered = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : files("configs/dual", ".yml")) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            auto base = parse_config(config_file);
            base.owner_bypass_entries = base.owner_bypass_ways = 2;
            const auto context = trace_path + " on " + config_path;
            std::vector<TraceRecord> records;
            try {
                records = parse_trace(trace_file, base);
                replay(base, records);
            } catch (const std::exception&) {
                continue; // Too many agents for the config, or a negative test.
            }
            for (const bool resync : {false, true})
                for (const auto& variant : std::vector<std::pair<std::string, Config>>{
                         {"alone", base}, {"merge", merge_on(base)}, {"pool", with_pool(base, 4, 2)},
                         {"both", merge_on(with_pool(base, 8, 4))}}) {
                    // The "both" variant also takes the second parameter set.
                    const bool both = variant.first == "both";
                    auto off = variant.second;
                    if (resync) off.bypass_resync = BypassResync::HeldMask;
                    auto on = off;
                    on.split_filter_bits = both ? 16 : 8;
                    on.filter_hashes = both ? 2 : 1;
                    on.split_filter_period = both ? 8 : 16;
                    const auto at = context + ", " + variant.first + (resync ? ", resync" : "");
                    CoherenceModel off_model(off), on_model(on);
                    ByteScoreboard board(on);
                    Metrics metrics(on);
                    for (const auto& record : records) {
                        const auto step_at = at + " seq " + std::to_string(record.seq);
                        const auto expected = off_model.apply(record, false);
                        StepResult result;
                        try {
                            result = on_model.apply(record, false);
                            board.observe(record, result, on_model.snapshot(), true);
                            metrics.observe(result);
                        } catch (const std::exception& e) {
                            throw std::runtime_error(step_at + ": " + e.what());
                        }
                        check(result.read_bytes == expected.read_bytes, step_at + ": read bytes differ");
                        if (event_count(result, EventKind::BypassGrantFiltered) == 0) continue;
                        check(event_count(result, EventKind::BypassGrant) == 0 &&
                                  event_count(result, EventKind::BypassGrantRefused) == 0 &&
                                  std::any_of(result.events.begin(), result.events.end(), [](const Event& e) {
                                      return e.kind == EventKind::DirectoryAllocate && e.table == DirectoryTable::Region;
                                  }),
                              step_at + ": a filtered grant that is not a passed \"Neither\" allocation");
                    }
                    const auto& b = metrics.model_only_counters().bypass;
                    ++passed;
                    if (b.bypass_grants_filtered == 0) {
                        check(lockstep(trace_path, off, on, at + " against the filter off", [](Counters&, Counters&) {}),
                              at + ": filter equality did not run");
                        ++equal;
                    }
                    if (std::find(generated.begin(), generated.end(), trace_path) != generated.end())
                        filtered += b.bypass_grants_filtered;
                }
        }
    check(passed > 1000 && equal > 100 && filtered > 0,
          "too few runs: " + std::to_string(passed) + " passed, " + std::to_string(equal) + " equalities, " +
              std::to_string(filtered) + " generated filtered grants");
}

// A config file with the owner bypass (4 tags in 4 ways) and an 8-bit
// bypassed-line filter of 2 hashes (workloads/tests/README.md, Probe filters).
Config bloom_config(const std::string& name) {
    auto config = bypass_config(name);
    config.bypass_filter_bits = 8;
    return config;
}

std::vector<bool> filter_bits(std::initializer_list<std::size_t> set) {
    std::vector<bool> filter(8);
    for (const auto bucket : set) filter[bucket] = true;
    return filter;
}

// Hand-derived counts from workloads/tests/README.md (Probe filters, the three
// bloom traces), made from the specification before the model had the filter,
// with the filter on and off and the skip trace with the resync too; then which
// record skips or clears, the filters, and two directed clears.
void bloom_trace_replay() {
    using Case = HandCount;
    const Counts skip{
        {"read_ops", 5}, {"write_ops", 3}, {"cache_read_hits", 2}, {"cache_data_misses", 6},
        {"directory_demand_lookups", 5}, {"memory_line_reads", 6}, {"memory_line_writes", 1},
        {"downgraded_lines", 2}, {"dirty_writeback_lines.coherence", 1}, {"split_line_allocations", 4},
        {"split_owner_transfers", 1}, {"empty_probe_targets", 1}, {"data_miss_causes.cold", 6},
        {"peak_line_entries_live", 4}, {"peak_region_entries_live", 1}, {"bypass.bypassed_misses", 1},
        {"bypass.bypass_grants", 1}, {"bypass.bypass_revocations.split", 1}, {"bypass.bypass_stale_probes", 2},
        {"bypass.bypass_filter_skips", 1}};
    const Counts skip_messages{
        {"GetS", 3}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 3}, {"ProbeS", 2}, {"ProbeI", 1}, {"ProbeData", 1},
        {"ProbeDone", 3}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 6}, {"MemWrite", 1}, {"MemData", 6},
        {"MemAck", 1}, {"total.coherence", 41}};
    const Links skip_links{{"cache_to_directory", {14, 140, 64, 204}}, {"directory_to_cache", {13, 130, 320, 450}},
                           {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}};
    auto skip_resync = bloom_config("dual-default");
    skip_resync.bypass_resync = BypassResync::HeldMask;
    const Counts clear{
        {"read_ops", 5}, {"write_ops", 3}, {"cache_data_misses", 8}, {"directory_demand_lookups", 7},
        {"memory_line_reads", 8}, {"memory_line_writes", 1}, {"downgraded_lines", 2},
        {"invalidated_lines.directory_replacement", 2}, {"dirty_writeback_lines.directory_replacement", 1},
        {"region_directory_evictions", 2}, {"split_line_allocations", 4}, {"split_owner_transfers", 2},
        {"empty_probe_targets", 1}, {"data_miss_causes.cold", 8}, {"peak_line_entries_live", 4},
        {"peak_region_entries_live", 1}, {"bypass.bypassed_misses", 1}, {"bypass.bypass_grants", 3},
        {"bypass.bypass_revocations.split", 2}, {"bypass.bypass_revocations.region_replacement", 1},
        {"bypass.bypass_stale_probes", 1}, {"bypass.bypass_sweep_probes", 2}, {"bypass.bypass_filter_skips", 1},
        {"bypass.bypass_filter_clears", 2}};
    const Counts clear_messages{
        {"GetS", 5}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 5}, {"ProbeS", 2}, {"ProbeI", 3}, {"ProbeData", 1},
        {"ProbeDone", 5}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 8}, {"MemWrite", 1}, {"MemData", 8},
        {"MemAck", 1}, {"total.coherence", 50}, {"total.directory_replacement", 7}};
    const Links clear_links{{"cache_to_directory", {20, 200, 64, 264}}, {"directory_to_cache", {19, 190, 448, 638}},
                            {"directory_to_memory", {9, 90, 64, 154}}, {"memory_to_directory", {9, 90, 512, 602}}};
    auto release_config = bloom_config("dual-default");
    release_config.cpu_cache_lines = release_config.cache_ways = 2;
    const Counts release{
        {"read_ops", 7}, {"write_ops", 1}, {"cache_data_misses", 8}, {"directory_demand_lookups", 7},
        {"memory_line_reads", 8}, {"directory_release_lookups", 3}, {"invalidated_lines.cache_replacement", 3},
        {"downgraded_lines", 1}, {"split_line_allocations", 4}, {"split_owner_transfers", 1},
        {"empty_probe_targets", 1}, {"data_miss_causes.cold", 7}, {"data_miss_causes.cache_replacement", 1},
        {"peak_line_entries_live", 4}, {"peak_region_entries_live", 2}, {"bypass.bypassed_misses", 1},
        {"bypass.bypass_grants", 3}, {"bypass.bypass_revocations.split", 2}, {"bypass.bypass_stale_probes", 1},
        {"bypass.bypass_unseen_releases", 1}, {"bypass.bypass_filter_skips", 2}, {"bypass.bypass_filter_clears", 1}};
    const Counts release_messages{
        {"GetS", 6}, {"GetM", 1}, {"PutS", 3}, {"GrantS", 3}, {"GrantM", 4}, {"ReleaseAck", 3}, {"ProbeS", 2},
        {"ProbeDone", 2}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 8}, {"MemData", 8},
        {"PutS.cache_replacement", 3}, {"ReleaseAck.cache_replacement", 3}, {"total.coherence", 48},
        {"total.cache_replacement", 6}};
    const Links release_links{{"cache_to_directory", {19, 190, 0, 190}}, {"directory_to_cache", {19, 190, 448, 638}},
                              {"directory_to_memory", {8, 80, 0, 80}}, {"memory_to_directory", {8, 80, 512, 592}}};
    // With the filter off each skip is an empty ProbeI and its ProbeDone, a stale probe.
    const auto off = [](Config config) {
        config.bypass_filter_bits = 0;
        return config;
    };
    const auto with_probes = [](Links links, std::uint64_t probes) {
        for (const auto* link : {"cache_to_directory", "directory_to_cache"}) {
            links[link][0] += probes;
            links[link][1] += 10 * probes;
            links[link][3] += 10 * probes;
        }
        return links;
    };
    const std::vector<Case> cases{
        {"probe-filter-bloom-skip", "dual-default", bloom_config("dual-default"), skip, skip_messages, skip_links},
        {"probe-filter-bloom-skip", "dual-default, filter off", off(bloom_config("dual-default")),
         with(skip, {{"empty_probe_targets", 2}, {"bypass.bypass_stale_probes", 3}, {"bypass.bypass_filter_skips", 0}}),
         with(skip_messages, {{"ProbeI", 2}, {"ProbeDone", 4}, {"total.coherence", 43}}), with_probes(skip_links, 1)},
        {"probe-filter-bloom-skip", "dual-default, resync", skip_resync,
         with(skip, {{"split_owner_transfers", 2}, {"empty_probe_targets", 0}, {"bypass.bypass_stale_probes", 0},
                     {"bypass.bypass_filter_skips", 0}, {"bypass.bypass_filter_clears", 1}}),
         with(skip_messages, {{"ProbeI", 0}, {"ProbeDone", 2}, {"total.coherence", 39}}),
         {{"cache_to_directory", {13, 130, 64, 194}}, {"directory_to_cache", {12, 120, 320, 440}},
          {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}}},
        {"probe-filter-bloom-clear", "dual-small-e", bloom_config("dual-small-e"), clear, clear_messages, clear_links},
        {"probe-filter-bloom-clear", "dual-small-e, filter off", off(bloom_config("dual-small-e")),
         with(clear, {{"empty_probe_targets", 2}, {"bypass.bypass_stale_probes", 2}, {"bypass.bypass_filter_skips", 0},
                      {"bypass.bypass_filter_clears", 0}}),
         with(clear_messages, {{"ProbeI", 4}, {"ProbeDone", 6}, {"total.coherence", 52}}), with_probes(clear_links, 1)},
        {"probe-filter-bloom-release", "dual-default, 2-line CPU cache", release_config, release, release_messages,
         release_links},
        {"probe-filter-bloom-release", "dual-default, 2-line CPU cache, filter off", off(release_config),
         with(release, {{"empty_probe_targets", 3}, {"bypass.bypass_stale_probes", 3}, {"bypass.bypass_filter_skips", 0},
                        {"bypass.bypass_filter_clears", 0}}),
         // Seq 4's GetS sends a ProbeS, seq 7's GetM a ProbeI.
         with(release_messages, {{"ProbeS", 3}, {"ProbeI", 1}, {"ProbeDone", 4}, {"total.coherence", 52}}),
         with_probes(release_links, 2)},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);

    // Which record skips or clears; the CPU's filter after each record.
    const auto per_record = [](const Config& config, const std::string& trace, const std::set<std::uint32_t>& skips,
                               const std::set<std::uint32_t>& clears) {
        std::ifstream file("workloads/tests/" + trace + "-v1.trace");
        CoherenceModel model(config);
        std::vector<std::vector<bool>> cpu_filters;
        for (const auto& record : parse_trace(file, config)) {
            const auto step = model.apply(record);
            CHECK(event_count(step, EventKind::BypassFilterSkip) == skips.count(record.seq));
            CHECK(event_count(step, EventKind::BypassFilterClear) == clears.count(record.seq));
            cpu_filters.push_back(model.snapshot().bypass_filters.at(0));
        }
        return cpu_filters;
    };
    const auto none = filter_bits({});
    const auto g1 = filter_bits({0, 7}); // Line 1's buckets: 7 under hash 0, 0 under hash 1.
    auto filters = per_record(bloom_config("dual-default"), "probe-filter-bloom-skip", {3}, {});
    CHECK(filters[0] == none && filters[1] == g1 && filters[7] == g1);
    // The skip names the owner it did not probe (the CPU), not the requester.
    CHECK((agent_lines(trace_steps(bloom_config("dual-default"), "probe-filter-bloom-skip")[3],
                       EventKind::BypassFilterSkip) == std::vector<std::pair<std::uint32_t, std::uint64_t>>{{0, 0x80}}));
    filters = per_record(skip_resync, "probe-filter-bloom-skip", {}, {2});
    CHECK(filters[1] == g1 && filters[2] == none);
    filters = per_record(bloom_config("dual-small-e"), "probe-filter-bloom-clear", {7}, {4, 5});
    CHECK(filters[3] == g1 && filters[4] == none);
    filters = per_record(release_config, "probe-filter-bloom-release", {4, 7}, {4});
    CHECK(filters[3] == g1 && filters[4] == none);
    // At seq 4 the clear is published by the victim's ReleaseAck, before the GetS.
    const auto release_steps = trace_steps(release_config, "probe-filter-bloom-release");
    const auto& events = release_steps[4].events;
    const auto at = [&](EventKind kind) {
        return std::find_if(events.begin(), events.end(), [&](const Event& e) { return e.kind == kind; });
    };
    CHECK(at(EventKind::BypassFilterClear) < at(EventKind::ReleaseAck) && at(EventKind::ReleaseAck) < at(EventKind::GetS));

    // The CPU's miss in H sweeps its own last entry G, and the same Commit grants
    // it H: it still owns an entry, so its filter, holding G1's fill, stays.
    auto one_entry = bloom_config("dual-small-e");
    CoherenceModel own_sweep(one_entry);
    own_sweep.apply(read(0, 0, 0xc0));
    own_sweep.apply(write(1, 0, 0x2222222222222222, 0x40));
    const auto swept = own_sweep.apply(read(2, 0, 0x1c0));
    CHECK(event_count(swept, EventKind::BypassRevoke) == 1 && event_count(swept, EventKind::BypassGrant) == 1 &&
          event_count(swept, EventKind::BypassFilterClear) == 0 && own_sweep.snapshot().bypass_filters[0] == g1);
    // One-line sets: the CPU's write of G1 releases its last line of G, G3,
    // freeing G (one clear, at the ReleaseAck), and its GetM is then granted G again.
    auto one_way = bloom_config("dual-default");
    one_way.cpu_cache_lines = one_way.accel_cache_lines = 2;
    one_way.cache_ways = 1;
    CoherenceModel regrant(one_way);
    regrant.apply(read(0, 0, 0xc0));
    const auto again = regrant.apply(write(1, 0, 0x2222222222222222, 0x40));
    CHECK(event_count(again, EventKind::BypassFilterClear) == 1 && event_count(again, EventKind::BypassGrant) == 1 &&
          event_count(again, EventKind::BypassFill) == 0);
    regrant.apply(write(2, 0, 0x1111111111111111, 0x0)); // G0 by bypass: line 0, bucket 0 under both hashes.
    CHECK(regrant.snapshot().bypass_filters[0] == filter_bits({0}));
}

// Bypassed-line filter properties (docs/protocol.md, Bypassed-line filter and
// Filter invariants) on every test trace and the generated random traces
// (DGC_REPLAY_TEST_TRACES), on every dual config with 2 tags in 2 ways, alone,
// with lazy merge and with a 4-slot 2-way pool, with a 16-bit filter of one
// hash, and with both merge and an 8-slot 4-way pool, with a 32-bit filter of
// two hashes; each alone, with the resync, with the recently-split filter (8
// bits, period 16) and with both:
// - each record is applied with the bypassed-line filter off and on: read bytes
//   agree, and the filter run passes the invariants (B's included) and the full
//   scoreboard after every record;
// - a skip is a split of a revoked entry whose target bit was clear, and its
//   record sends no coherence probe; with the resync nothing is skipped;
// - a clear's agent owns no granted or revoked entry after its record, unless
//   a victim's ReleaseAck cleared it before the record's demand;
// - a run that skips nothing equals the filter-off run after every record.
// Summed over the generated traces, probes are skipped, filters clear, and the
// equality runs more than 100 times.
void bloom_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    std::uint64_t passed = 0, equal = 0, skipped = 0, cleared = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : files("configs/dual", ".yml")) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            auto base = parse_config(config_file);
            base.owner_bypass_entries = base.owner_bypass_ways = 2;
            const auto context = trace_path + " on " + config_path;
            std::vector<TraceRecord> records;
            try {
                records = parse_trace(trace_file, base);
                replay(base, records);
            } catch (const std::exception&) {
                continue; // Too many agents for the config, or a negative test.
            }
            for (const bool resync : {false, true})
                for (const bool split : {false, true})
                    for (const auto& variant : std::vector<std::pair<std::string, Config>>{
                             {"alone", base}, {"merge", merge_on(base)}, {"pool", with_pool(base, 4, 2)},
                             {"both", merge_on(with_pool(base, 8, 4))}}) {
                        // The "both" variant also takes the second parameter set.
                        const bool both = variant.first == "both";
                        auto off = variant.second;
                        off.filter_hashes = both ? 2 : 1;
                        if (resync) off.bypass_resync = BypassResync::HeldMask;
                        if (split) {
                            off.split_filter_bits = 8;
                            off.split_filter_period = 16;
                        }
                        auto on = off;
                        on.bypass_filter_bits = both ? 32 : 16;
                        const auto at = context + ", " + variant.first + (resync ? ", resync" : "") +
                                        (split ? ", split filter" : "");
                        CoherenceModel off_model(off), on_model(on);
                        ByteScoreboard board(on);
                        Metrics metrics(on);
                        for (const auto& record : records) {
                            const auto step_at = at + " seq " + std::to_string(record.seq);
                            const auto expected = off_model.apply(record, false);
                            StepResult result;
                            try {
                                result = on_model.apply(record, false);
                                board.observe(record, result, on_model.snapshot(), true);
                                metrics.observe(result);
                            } catch (const std::exception& e) {
                                throw std::runtime_error(step_at + ": " + e.what());
                            }
                            check(result.read_bytes == expected.read_bytes, step_at + ": read bytes differ");
                            // Only a victim's ReleaseAck, before the demand, can clear an
                            // agent whose own demand's Commit then grants it again.
                            const auto demand_event = std::find_if(
                                result.events.begin(), result.events.end(), [](const Event& x) {
                                    return x.kind == EventKind::GetS || x.kind == EventKind::GetM ||
                                           x.kind == EventKind::Upgrade;
                                });
                            for (auto e = result.events.begin(); e != result.events.end(); ++e)
                                if (e->kind == EventKind::BypassFilterClear)
                                    check(e < demand_event || std::none_of(on_model.snapshot().dual_regions.begin(),
                                                             on_model.snapshot().dual_regions.end(),
                                                             [&](const RegionEntry& region) {
                                                                 return region.valid && region.owner == e->agent &&
                                                                        region.bypass != BypassState::None;
                                                             }),
                                          step_at + ": a cleared filter's agent owns a granted or revoked entry");
                            if (event_count(result, EventKind::BypassFilterSkip) == 0) continue;
                            const auto& demand = *std::find_if(result.events.begin(), result.events.end(),
                                                               [](const Event& e) {
                                                                   return e.kind == EventKind::GetS ||
                                                                          e.kind == EventKind::GetM;
                                                               });
                            check(!resync && !demand.found_entry && demand.found_region_bypassed &&
                                      !demand.found_region_present &&
                                      std::none_of(result.events.begin(), result.events.end(), [](const Event& e) {
                                          return (e.kind == EventKind::ProbeS || e.kind == EventKind::ProbeI) &&
                                                 e.cause == Cause::Coherence;
                                      }),
                                  step_at + ": a skip that is not a probe-free split of a clear bit");
                        }
                        const auto& b = metrics.model_only_counters().bypass;
                        ++passed;
                        if (b.bypass_filter_skips == 0) {
                            check(lockstep(trace_path, off, on, at + " against the filter off",
                                           [](Counters&, Counters&) {}),
                                  at + ": filter equality did not run");
                            ++equal;
                        }
                        if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                        skipped += b.bypass_filter_skips;
                        cleared += b.bypass_filter_clears;
                    }
        }
    check(passed > 1000 && equal > 100 && skipped > 0 && cleared > 0,
          "too few runs: " + std::to_string(passed) + " passed, " + std::to_string(equal) + " equalities, " +
              std::to_string(skipped) + " generated skips, " + std::to_string(cleared) + " generated clears");
}

// A config file with the non-inclusive filter (workloads/tests/README.md,
// Non-inclusive line directory) and the README's field changes.
Config hidden_config(const std::string& name, std::uint64_t buckets, std::uint64_t bits,
                     const std::function<void(Config&)>& change = [](Config&) {}) {
    auto config = config_file(name);
    config.hidden_filter_buckets = buckets;
    config.hidden_filter_counter_bits = bits;
    change(config);
    return config;
}

// Hand-derived counts from workloads/tests/README.md (Non-inclusive line
// directory), made from the specification before the model had the filter;
// then each trace's table searches and final counters, and merge-first's
// equality with the filter off.
void non_inclusive_trace_replay() {
    using Case = HandCount;
    const auto one_entry = [](Config& c) { c.directory_line_entries = c.directory_line_ways = 1; };
    const auto permission = [](Config c) {
        c.upgrade_grant = UpgradeGrant::Permission;
        return c;
    };
    const auto l1 = hidden_config("line-evict", 4, 2, one_entry);
    const auto l4 = hidden_config("line-a4", 4, 2, one_entry);
    const auto ds = hidden_config("dual-small-l", 4, 2);
    const auto ds_1e = hidden_config("dual-small-l", 4, 2, [](Config& c) {
        c.directory_region_entries = c.directory_region_ways = 1;
    });
    const auto two_lines = hidden_config("dual-small-l", 1, 2, [](Config& c) {
        c.cpu_cache_lines = c.accel_cache_lines = c.cache_ways = 2;
    });
    const auto merge_first = hidden_config("dual-small-l", 4, 2, [](Config& c) {
        c.dual_merge = DualMerge::Lazy;
        c.accel_cache_lines = c.cache_ways = 1;
    });
    const auto merge_hide = hidden_config("dual-small-l", 4, 2, [](Config& c) {
        c.dual_merge = DualMerge::Lazy;
        c.accel_cache_lines = c.cache_ways = 2;
    });
    const auto exclusive = hidden_config("line-evict-exclusive", 4, 2, one_entry);
    const auto pool = hidden_config("dual-default", 4, 2, [](Config& c) {
        c.dual_pool_entries = c.dual_pool_ways = 2;
    });

    const Counts hide_search{
        {"read_ops", 6}, {"write_ops", 1}, {"cache_read_hits", 1}, {"cache_data_misses", 5},
        {"cache_permission_misses", 1}, {"directory_demand_lookups", 6}, {"directory_release_lookups", 1},
        {"memory_line_reads", 6}, {"memory_line_writes", 1}, {"invalidated_lines.coherence", 1},
        {"invalidated_lines.cache_replacement", 1}, {"invalidated_lines.directory_replacement", 1},
        {"dirty_writeback_lines.directory_replacement", 1}, {"line_directory_evictions", 4},
        {"peak_line_entries_live", 1}, {"data_miss_causes.cold", 5}, {"permission_miss_causes.shared_grant", 1},
        {"hidden_filter.hidden_victims", 3}, {"hidden_filter.hidden_victim_copies", 4},
        {"hidden_filter.hidden_releases", 1}, {"hidden_filter.hidden_searches", 1},
        {"hidden_filter.hidden_search_holders", 1}, {"hidden_filter.hidden_requester_copies", 1},
        {"hidden_filter.peak_hidden_copies", 2}};
    const Counts hide_search_messages{
        {"GetS", 5}, {"GetM", 1}, {"PutS", 1}, {"GrantS", 5}, {"GrantM", 1}, {"ReleaseAck", 1}, {"ProbeI", 2},
        {"ProbeData", 1}, {"ProbeDone", 2}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemWrite", 1},
        {"MemData", 6}, {"MemAck", 1}, {"total.coherence", 38}, {"total.cache_replacement", 2},
        {"total.directory_replacement", 5}};
    const Links hide_search_links{{"cache_to_directory", {16, 160, 64, 224}}, {"directory_to_cache", {15, 150, 384, 534}},
                                  {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}};
    const Counts false_positive{
        {"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 4}, {"cache_permission_misses", 1},
        {"directory_demand_lookups", 5}, {"memory_line_reads", 5}, {"line_directory_evictions", 3},
        {"peak_line_entries_live", 1}, {"empty_probe_targets", 2}, {"data_miss_causes.cold", 4},
        {"permission_miss_causes.shared_grant", 1}, {"hidden_filter.hidden_victims", 3},
        {"hidden_filter.hidden_victim_copies", 4}, {"hidden_filter.hidden_searches", 2},
        {"hidden_filter.hidden_requester_copies", 1}, {"hidden_filter.hidden_empty_searches", 1},
        {"hidden_filter.peak_hidden_copies", 3}};
    const Counts overflow{
        {"read_ops", 5}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5}, {"memory_line_reads", 5},
        {"invalidated_lines.directory_replacement", 2}, {"line_directory_evictions", 3},
        {"peak_line_entries_live", 1}, {"data_miss_causes.cold", 5}, {"hidden_filter.hidden_victims", 2},
        {"hidden_filter.hidden_victim_copies", 2}, {"hidden_filter.hidden_overflow_victims", 1},
        {"hidden_filter.hidden_searches", 1}, {"hidden_filter.hidden_search_holders", 1},
        {"hidden_filter.peak_hidden_copies", 1}};
    const Counts write_all{
        {"read_ops", 5}, {"write_ops", 1}, {"cache_data_misses", 6}, {"directory_demand_lookups", 6},
        {"memory_line_reads", 6}, {"memory_line_writes", 1}, {"downgraded_lines", 1},
        {"invalidated_lines.coherence", 3}, {"dirty_writeback_lines.coherence", 1}, {"line_directory_evictions", 2},
        {"peak_line_entries_live", 1}, {"data_miss_causes.cold", 5}, {"data_miss_causes.coherence", 1},
        {"hidden_filter.hidden_victims", 2}, {"hidden_filter.hidden_victim_copies", 4},
        {"hidden_filter.hidden_searches", 1}, {"hidden_filter.hidden_search_holders", 3},
        {"hidden_filter.peak_hidden_copies", 3}};
    const Counts write_all_messages{
        {"GetS", 5}, {"GetM", 1}, {"GrantS", 5}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeI", 3}, {"ProbeData", 1},
        {"ProbeDone", 4}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemWrite", 1}, {"MemData", 6},
        {"MemAck", 1}, {"total.coherence", 47}};
    const Counts write_all_empty{
        {"read_ops", 4}, {"write_ops", 1}, {"cache_data_misses", 5}, {"directory_demand_lookups", 5},
        {"memory_line_reads", 5}, {"memory_line_writes", 1}, {"downgraded_lines", 1},
        {"invalidated_lines.coherence", 2}, {"dirty_writeback_lines.coherence", 1}, {"empty_probe_targets", 1},
        {"line_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"data_miss_causes.cold", 5},
        {"hidden_filter.hidden_victims", 2}, {"hidden_filter.hidden_victim_copies", 3},
        {"hidden_filter.hidden_searches", 1}, {"hidden_filter.hidden_search_holders", 2},
        {"hidden_filter.peak_hidden_copies", 2}};
    const Counts dual_owner{
        {"read_ops", 5}, {"write_ops", 2}, {"cache_read_hits", 1}, {"cache_data_misses", 5},
        {"cache_permission_misses", 1}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
        {"memory_line_writes", 1}, {"downgraded_lines", 1}, {"invalidated_lines.coherence", 1},
        {"dirty_writeback_lines.coherence", 1}, {"line_directory_evictions", 2}, {"peak_line_entries_live", 1},
        {"peak_region_entries_live", 1}, {"split_line_allocations", 2}, {"owner_region_lookups", 1},
        {"data_miss_causes.cold", 4}, {"data_miss_causes.coherence", 1}, {"permission_miss_causes.shared_grant", 1},
        {"hidden_filter.hidden_victims", 2}, {"hidden_filter.hidden_victim_copies", 3},
        {"hidden_filter.hidden_searches", 1}, {"hidden_filter.hidden_search_holders", 1},
        {"hidden_filter.hidden_requester_copies", 1}, {"hidden_filter.hidden_line_allocations", 1},
        {"hidden_filter.peak_hidden_copies", 2}};
    const Counts dual_messages{
        {"GetS", 4}, {"GetM", 2}, {"GrantS", 4}, {"GrantM", 2}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeData", 1},
        {"ProbeDone", 2}, {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemWrite", 1}, {"MemData", 6},
        {"MemAck", 1}, {"total.coherence", 43}};
    const Links dual_links{{"cache_to_directory", {15, 150, 64, 214}}, {"directory_to_cache", {14, 140, 384, 524}},
                           {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}};
    const Counts dual_split{
        {"read_ops", 4}, {"write_ops", 2}, {"cache_data_misses", 5}, {"cache_permission_misses", 1},
        {"directory_demand_lookups", 6}, {"memory_line_reads", 6}, {"memory_line_writes", 1},
        {"downgraded_lines", 1}, {"invalidated_lines.coherence", 1}, {"dirty_writeback_lines.coherence", 1},
        {"line_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1},
        {"split_line_allocations", 3}, {"data_miss_causes.cold", 4}, {"data_miss_causes.coherence", 1},
        {"permission_miss_causes.shared_grant", 1}, {"hidden_filter.hidden_victims", 2},
        {"hidden_filter.hidden_victim_copies", 3}, {"hidden_filter.hidden_searches", 1},
        {"hidden_filter.hidden_search_holders", 1}, {"hidden_filter.hidden_requester_copies", 1},
        {"hidden_filter.peak_hidden_copies", 2}};
    const Counts dual_neither{
        {"read_ops", 4}, {"write_ops", 3}, {"cache_data_misses", 6}, {"cache_permission_misses", 1},
        {"directory_demand_lookups", 7}, {"memory_line_reads", 7}, {"memory_line_writes", 2},
        {"invalidated_lines.coherence", 1}, {"invalidated_lines.directory_replacement", 1},
        {"dirty_writeback_lines.coherence", 1}, {"dirty_writeback_lines.directory_replacement", 1},
        {"downgraded_lines", 1}, {"line_directory_evictions", 2}, {"region_directory_evictions", 1},
        {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"split_line_allocations", 2},
        {"data_miss_causes.cold", 5}, {"data_miss_causes.coherence", 1}, {"permission_miss_causes.shared_grant", 1},
        {"hidden_filter.hidden_victims", 2}, {"hidden_filter.hidden_victim_copies", 3},
        {"hidden_filter.hidden_searches", 1}, {"hidden_filter.hidden_search_holders", 1},
        {"hidden_filter.hidden_requester_copies", 1}, {"hidden_filter.hidden_line_allocations", 1},
        {"hidden_filter.peak_hidden_copies", 2}};
    const Counts dual_release{
        {"read_ops", 6}, {"cache_data_misses", 6}, {"directory_demand_lookups", 6}, {"memory_line_reads", 6},
        {"directory_release_lookups", 2}, {"invalidated_lines.cache_replacement", 2}, {"line_directory_evictions", 3},
        {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"split_line_allocations", 2},
        {"empty_probe_targets", 2}, {"data_miss_causes.cold", 6}, {"hidden_filter.hidden_victims", 3},
        {"hidden_filter.hidden_victim_copies", 4}, {"hidden_filter.hidden_releases", 1},
        {"hidden_filter.hidden_searches", 2}, {"hidden_filter.hidden_empty_searches", 2},
        {"hidden_filter.hidden_line_allocations", 2}, {"hidden_filter.peak_hidden_copies", 3}};
    const Counts merge_hidden{
        {"read_ops", 4}, {"write_ops", 2}, {"cache_read_hits", 2}, {"cache_data_misses", 4},
        {"directory_demand_lookups", 4}, {"memory_line_reads", 4}, {"memory_line_writes", 1},
        {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"line_directory_evictions", 1},
        {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1}, {"split_line_allocations", 2},
        {"split_owner_transfers", 1}, {"owner_region_lookups", 1}, {"data_miss_causes.cold", 4},
        {"hidden_filter.hidden_victims", 1}, {"hidden_filter.hidden_victim_copies", 2},
        {"hidden_filter.peak_hidden_copies", 2}};
    const Counts exclusive_counts{
        {"read_ops", 7}, {"write_ops", 1}, {"cache_data_misses", 7}, {"cache_permission_misses", 1},
        {"directory_demand_lookups", 8}, {"directory_release_lookups", 2}, {"memory_line_reads", 8},
        {"downgraded_lines", 2}, {"empty_probe_targets", 1}, {"invalidated_lines.coherence", 1},
        {"invalidated_lines.cache_replacement", 2}, {"invalidated_lines.directory_replacement", 2},
        {"line_directory_evictions", 4}, {"peak_line_entries_live", 1}, {"data_miss_causes.cold", 6},
        {"data_miss_causes.cache_replacement", 1}, {"permission_miss_causes.sharer_present", 1},
        {"hidden_filter.hidden_victims", 2}, {"hidden_filter.hidden_victim_copies", 4},
        {"hidden_filter.hidden_releases", 2}, {"hidden_filter.hidden_searches", 2},
        {"hidden_filter.hidden_search_holders", 1}, {"hidden_filter.hidden_empty_searches", 1},
        {"hidden_filter.peak_hidden_copies", 3}};
    const std::vector<Case> cases{
        {"non-inclusive-hide-search", "L1", l1, hide_search, hide_search_messages, hide_search_links},
        {"non-inclusive-hide-search", "L1, permission", permission(l1),
         with(hide_search, {{"memory_line_reads", 5}, {"permission_only_grants", 1}}),
         with(hide_search_messages, {{"GetM", 0}, {"Upgrade", 1}, {"MemRead", 5}, {"MemData", 5},
                                     {"total.coherence", 36}}),
         {{"cache_to_directory", {16, 160, 64, 224}}, {"directory_to_cache", {15, 150, 320, 470}},
          {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}},
        {"non-inclusive-false-positive", "L1", l1, false_positive,
         {{"GetS", 4}, {"GetM", 1}, {"GrantS", 4}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeDone", 2},
          {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemData", 5}, {"total.coherence", 34}},
         {{"cache_to_directory", {12, 120, 0, 120}}, {"directory_to_cache", {12, 120, 320, 440}},
          {"directory_to_memory", {5, 50, 0, 50}}, {"memory_to_directory", {5, 50, 320, 370}}}},
        {"non-inclusive-overflow", "L1-1bit", hidden_config("line-evict", 4, 1, one_entry), overflow,
         {{"GetS", 5}, {"GrantS", 5}, {"ProbeS", 1}, {"ProbeI", 2}, {"ProbeDone", 3}, {"Commit", 5},
          {"CommitAck", 5}, {"MemRead", 5}, {"MemData", 5}, {"ProbeI.directory_replacement", 2},
          {"ProbeDone.directory_replacement", 2}, {"total.coherence", 32}, {"total.directory_replacement", 4}},
         {{"cache_to_directory", {13, 130, 0, 130}}, {"directory_to_cache", {13, 130, 320, 450}},
          {"directory_to_memory", {5, 50, 0, 50}}, {"memory_to_directory", {5, 50, 320, 370}}}},
        {"non-inclusive-write-all", "L4", l4, write_all, write_all_messages,
         {{"cache_to_directory", {17, 170, 64, 234}}, {"directory_to_cache", {16, 160, 384, 544}},
          {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}}},
        {"non-inclusive-write-all-empty", "L4", l4, write_all_empty,
         {{"GetS", 4}, {"GetM", 1}, {"GrantS", 4}, {"GrantM", 1}, {"ProbeS", 1}, {"ProbeI", 3}, {"ProbeData", 1},
          {"ProbeDone", 4}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemWrite", 1}, {"MemData", 5},
          {"MemAck", 1}, {"total.coherence", 41}},
         {{"cache_to_directory", {15, 150, 64, 214}}, {"directory_to_cache", {14, 140, 320, 460}},
          {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}},
        {"non-inclusive-write-all-alias", "L4", l4,
         with(write_all, {{"invalidated_lines.directory_replacement", 1}, {"hidden_filter.hidden_victims", 1},
                          {"hidden_filter.hidden_victim_copies", 3}, {"hidden_filter.hidden_overflow_victims", 1}}),
         with(write_all_messages, {{"ProbeI", 4}, {"ProbeDone", 5}, {"ProbeI.directory_replacement", 1},
                                   {"ProbeDone.directory_replacement", 1}, {"total.directory_replacement", 2}}),
         {{"cache_to_directory", {18, 180, 64, 244}}, {"directory_to_cache", {17, 170, 384, 554}},
          {"directory_to_memory", {7, 70, 64, 134}}, {"memory_to_directory", {7, 70, 384, 454}}}},
        {"non-inclusive-dual-owner", "DS", ds, dual_owner, dual_messages, dual_links},
        {"non-inclusive-dual-split", "DS", ds, dual_split, dual_messages, dual_links},
        {"non-inclusive-dual-split", "DS, permission", permission(ds),
         with(dual_split, {{"memory_line_reads", 5}, {"permission_only_grants", 1}}),
         with(dual_messages, {{"GetM", 1}, {"Upgrade", 1}, {"MemRead", 5}, {"MemData", 5}, {"total.coherence", 41}}),
         {{"cache_to_directory", {15, 150, 64, 214}}, {"directory_to_cache", {14, 140, 320, 460}},
          {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}},
        {"non-inclusive-dual-neither", "DS-1e", ds_1e, dual_neither,
         {{"GetS", 4}, {"GetM", 3}, {"GrantS", 4}, {"GrantM", 3}, {"ProbeS", 1}, {"ProbeI", 2}, {"ProbeData", 2},
          {"ProbeDone", 3}, {"Commit", 7}, {"CommitAck", 7}, {"MemRead", 7}, {"MemWrite", 2}, {"MemData", 7},
          {"MemAck", 2}, {"total.coherence", 49}, {"total.directory_replacement", 5}},
         {{"cache_to_directory", {19, 190, 128, 318}}, {"directory_to_cache", {17, 170, 448, 618}},
          {"directory_to_memory", {9, 90, 128, 218}}, {"memory_to_directory", {9, 90, 448, 538}}}},
        {"non-inclusive-dual-release", "DS, 2-line caches, 1 counter", two_lines, dual_release,
         {{"GetS", 6}, {"PutS", 2}, {"GrantS", 5}, {"GrantM", 1}, {"ReleaseAck", 2}, {"ProbeS", 2}, {"ProbeDone", 2},
          {"Commit", 6}, {"CommitAck", 6}, {"MemRead", 6}, {"MemData", 6}, {"total.coherence", 40},
          {"total.cache_replacement", 4}},
         {{"cache_to_directory", {16, 160, 0, 160}}, {"directory_to_cache", {16, 160, 384, 544}},
          {"directory_to_memory", {6, 60, 0, 60}}, {"memory_to_directory", {6, 60, 384, 444}}}},
        {"non-inclusive-merge-hide", "merge, 2-line caches", merge_hide, merge_hidden,
         {{"GetS", 2}, {"GetM", 2}, {"GrantS", 2}, {"GrantM", 2}, {"ProbeS", 1}, {"ProbeData", 1}, {"ProbeDone", 1},
          {"Commit", 4}, {"CommitAck", 4}, {"MemRead", 4}, {"MemWrite", 1}, {"MemData", 4}, {"MemAck", 1},
          {"total.coherence", 29}},
         {{"cache_to_directory", {10, 100, 64, 164}}, {"directory_to_cache", {9, 90, 256, 346}},
          {"directory_to_memory", {5, 50, 64, 114}}, {"memory_to_directory", {5, 50, 256, 306}}}},
        {"non-inclusive-merge-unmerged", "DS, merge", merge_on(ds),
         {{"read_ops", 4}, {"write_ops", 2}, {"cache_read_hits", 1}, {"cache_data_misses", 5},
          {"directory_demand_lookups", 5}, {"memory_line_reads", 5}, {"memory_line_writes", 1},
          {"downgraded_lines", 1}, {"dirty_writeback_lines.coherence", 1}, {"invalidated_lines.coherence", 1},
          {"line_directory_evictions", 2}, {"peak_line_entries_live", 1}, {"peak_region_entries_live", 1},
          {"split_line_allocations", 2}, {"owner_region_lookups", 1}, {"data_miss_causes.cold", 4},
          {"data_miss_causes.coherence", 1}, {"dual_variant.unmerged_single_sharer_victims", 2},
          {"hidden_filter.hidden_victims", 2}, {"hidden_filter.hidden_victim_copies", 2},
          {"hidden_filter.hidden_searches", 1}, {"hidden_filter.hidden_search_holders", 1},
          {"hidden_filter.hidden_line_allocations", 1}, {"hidden_filter.peak_hidden_copies", 1}},
         {{"GetS", 3}, {"GetM", 2}, {"GrantS", 3}, {"GrantM", 2}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeData", 1},
          {"ProbeDone", 2}, {"Commit", 5}, {"CommitAck", 5}, {"MemRead", 5}, {"MemWrite", 1}, {"MemData", 5},
          {"MemAck", 1}, {"total.coherence", 37}},
         {{"cache_to_directory", {13, 130, 64, 194}}, {"directory_to_cache", {12, 120, 320, 440}},
          {"directory_to_memory", {6, 60, 64, 124}}, {"memory_to_directory", {6, 60, 320, 380}}}},
        {"non-inclusive-exclusive", "line-evict-exclusive, 1 line entry", exclusive, exclusive_counts,
         {{"GetS", 7}, {"GetM", 1}, {"PutS", 2}, {"GrantS", 3}, {"GrantM", 5}, {"ReleaseAck", 2}, {"ProbeS", 4},
          {"ProbeI", 3}, {"ProbeDone", 7}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemData", 8},
          {"total.coherence", 58}, {"total.directory_replacement", 4}, {"total.cache_replacement", 4}},
         {{"cache_to_directory", {25, 250, 0, 250}}, {"directory_to_cache", {25, 250, 512, 762}},
          {"directory_to_memory", {8, 80, 0, 80}}, {"memory_to_directory", {8, 80, 512, 592}}}},
        {"non-inclusive-pool", "dual-default, 2-slot pool", pool,
         {{"read_ops", 8}, {"write_ops", 1}, {"cache_read_hits", 1}, {"cache_data_misses", 7},
          {"cache_permission_misses", 1}, {"directory_demand_lookups", 8}, {"memory_line_reads", 8},
          {"memory_line_writes", 1}, {"invalidated_lines.coherence", 1}, {"invalidated_lines.directory_replacement", 1},
          {"invalidated_lines.split_replacement", 2}, {"dirty_writeback_lines.split_replacement", 1},
          {"line_directory_evictions", 3}, {"region_directory_evictions", 2}, {"peak_line_entries_live", 2},
          {"peak_region_entries_live", 1}, {"split_line_allocations", 2}, {"owner_region_lookups", 1},
          {"data_miss_causes.cold", 6}, {"data_miss_causes.split_replacement", 1},
          {"permission_miss_causes.shared_grant", 1}, {"dual_variant.pool_peak_entries_live", 2},
          {"dual_variant.region_entries_evicted_by_splits", 1},
          {"dual_variant.line_entries_evicted_by_region_allocations", 1}, {"hidden_filter.hidden_victims", 2},
          {"hidden_filter.hidden_victim_copies", 3}, {"hidden_filter.hidden_searches", 2},
          {"hidden_filter.hidden_search_holders", 2}, {"hidden_filter.hidden_requester_copies", 1},
          {"hidden_filter.hidden_line_allocations", 2}, {"hidden_filter.peak_hidden_copies", 2}},
         {{"GetS", 7}, {"GetM", 1}, {"GrantS", 4}, {"GrantM", 4}, {"ProbeS", 1}, {"ProbeI", 4}, {"ProbeData", 1},
          {"ProbeDone", 5}, {"Commit", 8}, {"CommitAck", 8}, {"MemRead", 8}, {"MemWrite", 1}, {"MemData", 8},
          {"MemAck", 1}, {"total.coherence", 52}, {"total.split_replacement", 7}, {"total.directory_replacement", 2}},
         {{"cache_to_directory", {22, 220, 64, 284}}, {"directory_to_cache", {21, 210, 512, 722}},
          {"directory_to_memory", {9, 90, 64, 154}}, {"memory_to_directory", {9, 90, 512, 602}}}},
    };
    std::string mismatches;
    for (const auto& test : cases) compare_hand_count(test, mismatches);

    // Table searches ({line demand, release, internal, region demand, release,
    // internal}) and the counters after the last record, from the README's walks.
    using Searches = std::array<std::uint64_t, 6>;
    const std::vector<std::tuple<const char*, Config, Searches, std::vector<std::uint32_t>>> ends{
        {"non-inclusive-hide-search", l1, {6, 1, 0, 0, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-hide-search", permission(l1), {6, 1, 0, 0, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-false-positive", l1, {5, 0, 0, 0, 0, 0}, {3, 0, 0, 0}},
        {"non-inclusive-overflow", hidden_config("line-evict", 4, 1, one_entry), {5, 0, 0, 0, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-write-all", l4, {6, 0, 0, 0, 0, 0}, {0, 1, 0, 0}},
        {"non-inclusive-write-all-empty", l4, {5, 0, 0, 0, 0, 0}, {0, 1, 0, 0}},
        {"non-inclusive-write-all-alias", l4, {6, 0, 0, 0, 0, 0}, {0, 0, 0, 0}},
        {"non-inclusive-dual-owner", ds, {6, 0, 0, 6, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-dual-split", ds, {6, 0, 0, 6, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-dual-split", permission(ds), {6, 0, 0, 6, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-dual-neither", ds_1e, {7, 0, 0, 7, 0, 0}, {0, 0, 1, 0}},
        {"non-inclusive-dual-release", two_lines, {6, 2, 0, 6, 2, 0}, {3}},
        {"non-inclusive-merge-hide", merge_hide, {4, 0, 0, 4, 0, 0}, {0, 2, 0, 0}},
        {"non-inclusive-merge-unmerged", merge_on(ds), {5, 0, 0, 5, 0, 2}, {0, 0, 1, 0}},
        {"non-inclusive-exclusive", exclusive, {8, 2, 0, 0, 0, 0}, {1, 0, 0, 0}},
        {"non-inclusive-pool", pool, {8, 0, 0, 8, 0, 0}, {0, 0, 0, 0}}};
    for (const auto& [trace, config, searches, counters] : ends) {
        std::ifstream file(std::string("workloads/tests/") + trace + "-v1.trace");
        const auto result = replay(config, parse_trace(file, config));
        const auto& m = *result.model_only_counters;
        const Searches got{m.directory_line_probes.demand, m.directory_line_probes.release,
                           m.directory_line_probes.internal, m.directory_region_probes.demand,
                           m.directory_region_probes.release, m.directory_region_probes.internal};
        for (std::size_t i = 0; i < got.size(); ++i)
            if (got[i] != searches[i])
                mismatches += std::string(trace) + ": table search " + std::to_string(i) + ": hand " +
                              std::to_string(searches[i]) + ", model " + std::to_string(got[i]) + "\n";
        if (result.final_state.hidden_counters != counters)
            mismatches += std::string(trace) + ": final counters differ\n";
    }
    // Merge before hide: the victim merges, so every count equals the filter-off run's.
    auto merge_off = merge_first;
    merge_off.hidden_filter_buckets = 0;
    std::ifstream on_file("workloads/tests/non-inclusive-merge-first-v1.trace");
    std::ifstream off_file("workloads/tests/non-inclusive-merge-first-v1.trace");
    const auto on = replay(merge_first, parse_trace(on_file, merge_first));
    const auto off = replay(merge_off, parse_trace(off_file, merge_off));
    CHECK(model_only_counter_values(*on.model_only_counters) == model_only_counter_values(*off.model_only_counters));
    CHECK(counter_values(on.counters) == counter_values(off.counters) &&
          v4_counter_values(on.v4_counters) == v4_counter_values(off.v4_counters));
    CHECK(on.model_only_counters->dual_variant.line_entry_merges == 1 &&
          on.model_only_counters->directory_region_probes.internal == 1 &&
          on.final_state.hidden_counters == std::vector<std::uint32_t>(4, 0));
    check(mismatches.empty(), "hand values differ:\n" + mismatches);
}

// Non-inclusive properties (decision 0013, Invariants and Tests 11-12) on every
// test trace and the generated random traces (DGC_REPLAY_TEST_TRACES), on every
// line and dual config that validates with the filter (not silent) and one line
// entry, with 4 counters of 2 bits and 1 counter of 1 bit, and in dual mode
// alone, with lazy merge and with a 4-slot 2-way pool:
// - each record is applied with the filter on and off: read bytes agree, and the
//   on run passes the invariants (N1-N6) and the full scoreboard after every record;
// - counters rebuilt from the events alone equal the model's after every record,
//   and their sum is hidden_victim_copies - hidden_releases -
//   hidden_search_holders - hidden_requester_copies;
// - a demand with no line entry and no set target bit searches exactly when its
//   target's rebuilt counter is above 0 at the demand, and a search probes every
//   other agent once, in ID order, and gets no data (N7);
// - every decrement removes a copy that was hidden before the record: a hidden
//   release's, each held search answer's and the requester's own (F1's N8);
// - a run that replaced no line entry equals the filter-off run in every counter.
// Summed over the generated traces, hides, overflows, searches, empty searches,
// hidden releases, requester copies, hidden-line allocations and unmerged hidden
// victims all occur.
void non_inclusive_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::vector<std::string> generated;
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) generated.push_back(path);
    traces.insert(traces.end(), generated.begin(), generated.end());
    auto configs = files("configs/line", ".yml");
    const auto dual_configs = files("configs/dual", ".yml");
    configs.insert(configs.end(), dual_configs.begin(), dual_configs.end());
    std::uint64_t passed = 0, equal = 0;
    std::map<std::string, std::uint64_t> total;
    for (const auto& trace_path : traces)
        for (const auto& config_path : configs) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            auto base = parse_config(config_file);
            if (base.clean_eviction == CleanEviction::Silent) continue; // Rejected with the filter.
            base.directory_line_entries = base.directory_line_ways = 1;
            std::vector<TraceRecord> records;
            try {
                records = parse_trace(trace_file, base);
                replay(base, records);
            } catch (const std::exception&) {
                continue; // Too many agents for the config, or a negative test.
            }
            std::vector<std::pair<std::string, Config>> variants{{"alone", base}};
            if (base.mode == Mode::Dual) {
                variants.emplace_back("merge", merge_on(base));
                variants.emplace_back("pool", with_pool(base, 4, 2));
            }
            for (const auto& filter : std::vector<std::pair<std::uint64_t, std::uint64_t>>{{4, 2}, {1, 1}})
                for (const auto& variant : variants) {
                    const auto& off = variant.second;
                    auto on = off;
                    on.hidden_filter_buckets = filter.first;
                    on.hidden_filter_counter_bits = filter.second;
                    const auto at = trace_path + " on " + config_path + ", " + variant.first + ", " +
                                    std::to_string(filter.first) + "x" + std::to_string(filter.second);
                    CoherenceModel off_model(off), on_model(on);
                    ByteScoreboard board(on);
                    Metrics off_metrics(off), metrics(on);
                    std::vector<std::uint32_t> rebuilt(filter.first);
                    std::map<std::string, std::uint64_t> counts;
                    for (const auto& record : records) {
                        const auto step_at = at + " seq " + std::to_string(record.seq);
                        const auto before = on_model.snapshot();
                        // A valid copy with no line entry and no set bit of its own region entry.
                        const auto was_hidden = [&](std::uint32_t agent, std::uint64_t line) {
                            const auto& cache = before.caches[agent];
                            if (find_cache_slot(on, cache, line) == cache.slots.size()) return false;
                            for (const auto& entry : before.directory)
                                if (entry.valid && entry.base == line) return false;
                            const auto region_bytes = on.line_bytes * on.region_lines;
                            for (const auto& region : before.dual_regions)
                                if (region.valid && region.base == line - line % region_bytes && region.owner == agent &&
                                    region.presence[(line - region.base) / on.line_bytes])
                                    return false;
                            return true;
                        };
                        const auto expected = off_model.apply(record, false);
                        off_metrics.observe(expected);
                        StepResult result;
                        try {
                            result = on_model.apply(record, false);
                            board.observe(record, result, on_model.snapshot(), true);
                            metrics.observe(result);
                        } catch (const std::exception& e) {
                            throw std::runtime_error(step_at + ": " + e.what());
                        }
                        check(result.read_bytes == expected.read_bytes, step_at + ": read bytes differ");
                        const Event* demand = nullptr;
                        bool should_search = false, searched = false, coherence_data = false;
                        std::uint32_t probed = 0, probes = 0;
                        std::optional<std::uint64_t> unmerged; // The last victim that failed the merge check.
                        for (const auto& e : result.events) {
                            auto& counter = rebuilt[hidden_bucket(on, e.line)];
                            switch (e.kind) {
                            case EventKind::GetS: case EventKind::GetM: case EventKind::Upgrade:
                                demand = &e;
                                should_search = !e.found_entry && !e.found_region_present && counter > 0;
                                break;
                            case EventKind::HiddenVictim:
                                counter += static_cast<std::uint32_t>(std::bitset<32>(e.holders).count());
                                check(counter < (1u << on.hidden_filter_counter_bits), step_at + ": a hide overflows");
                                ++counts["hides"];
                                if (unmerged == e.line) ++counts["unmerged hides"];
                                break;
                            case EventKind::HiddenOverflow: ++counts["overflows"]; break;
                            case EventKind::HiddenRelease:
                                check(counter > 0, step_at + ": a hidden release below 0");
                                check(was_hidden(e.agent, e.line), step_at + ": a hidden release of a covered copy");
                                --counter;
                                ++counts["releases"];
                                break;
                            case EventKind::HiddenSearch: {
                                const auto removed = std::bitset<32>(e.holders).count() + e.held;
                                check(removed <= counter, step_at + ": a search below 0");
                                for (std::uint32_t agent = 0; agent < on.agent_count; ++agent)
                                    if ((e.holders >> agent) & 1)
                                        check(was_hidden(agent, e.line), step_at + ": a held answer from a covered copy");
                                check(!e.held || was_hidden(e.agent, e.line),
                                      step_at + ": a requester's copy counted that was not hidden");
                                counter -= static_cast<std::uint32_t>(removed);
                                searched = true;
                                ++counts["searches"];
                                if (e.holders == 0 && !e.held) ++counts["empty searches"];
                                if (e.held) ++counts["requester copies"];
                                break;
                            }
                            case EventKind::HiddenLineAllocation: ++counts["line allocations"]; break;
                            case EventKind::UnmergedVictim: unmerged = e.line; break;
                            case EventKind::ProbeS: case EventKind::ProbeI:
                                if (demand && e.cause == Cause::Coherence && e.line == demand->line) {
                                    check((probed >> e.agent) == 0 && e.agent != demand->agent,
                                          step_at + ": a demand probe out of ID order");
                                    probed |= 1u << e.agent;
                                    ++probes;
                                }
                                break;
                            case EventKind::ProbeData: case EventKind::FwdData:
                                if (e.cause == Cause::Coherence) coherence_data = true;
                                break;
                            default: break;
                            }
                        }
                        check(searched == should_search, step_at + ": the search decision differs from the counter");
                        if (searched)
                            check(probes == on.agent_count - 1 && !coherence_data,
                                  step_at + ": a search does not probe every other agent once, without data");
                        check(rebuilt == on_model.snapshot().hidden_counters,
                              step_at + ": counters rebuilt from the events differ");
                        const auto& h = metrics.model_only_counters().hidden_filter;
                        std::uint64_t sum = 0;
                        for (const auto counter : rebuilt) sum += counter;
                        check(sum == h.hidden_victim_copies - h.hidden_releases - h.hidden_search_holders -
                                         h.hidden_requester_copies,
                              step_at + ": the counter identity fails");
                    }
                    ++passed;
                    if (metrics.counters().line_directory_evictions == 0) {
                        check(counter_values(metrics.counters()) == counter_values(off_metrics.counters()) &&
                                  v4_counter_values(metrics.v4_counters()) ==
                                      v4_counter_values(off_metrics.v4_counters()) &&
                                  model_only_counter_values(metrics.model_only_counters()) ==
                                      model_only_counter_values(off_metrics.model_only_counters()),
                              at + ": no line entry replaced, but the counters differ from the filter off");
                        ++equal;
                    }
                    if (std::find(generated.begin(), generated.end(), trace_path) == generated.end()) continue;
                    for (const auto& item : counts) total[item.first] += item.second;
                }
        }
    std::string summary = std::to_string(passed) + " passed, " + std::to_string(equal) + " equal";
    bool all = true;
    for (const auto* key : {"hides", "overflows", "searches", "empty searches", "releases", "requester copies",
                            "line allocations", "unmerged hides"}) {
        summary += std::string(", ") + key + " " + std::to_string(total[key]);
        all = all && total[key] > 0;
    }
    check(passed > 1000 && equal > 100 && all, "too few runs or events: " + summary);
}

// Hand-derived counts from workloads/tests/README.md (Oracle counters), made
// before running the model: the line-mode column in full, with its traffic, and
// the dual column's rows.
void oracle_trace_replay() {
    const HandCount line{"oracle-misses", "default", config_file("default"),
        {{"read_ops", 8}, {"write_ops", 2}, {"cache_read_hits", 1}, {"cache_data_misses", 7},
         {"cache_permission_misses", 2}, {"oracle_line_private_misses", 5}, {"oracle_region_private_misses", 3},
         {"directory_demand_lookups", 9}, {"memory_line_reads", 9}, {"memory_line_writes", 1},
         {"downgraded_lines", 1}, {"invalidated_lines.coherence", 1}, {"dirty_writeback_lines.coherence", 1},
         {"peak_line_entries_live", 4}, {"data_miss_causes.cold", 6}, {"data_miss_causes.coherence", 1},
         {"permission_miss_causes.shared_grant", 2}},
        {{"GetS", 7}, {"GetM", 2}, {"GrantS", 7}, {"GrantM", 2}, {"ProbeS", 1}, {"ProbeI", 1}, {"ProbeData", 1},
         {"ProbeDone", 2}, {"Commit", 9}, {"CommitAck", 9}, {"MemRead", 9}, {"MemWrite", 1}, {"MemData", 9},
         {"MemAck", 1}, {"total.coherence", 61}},
        {{"cache_to_directory", {21, 210, 64, 274}}, {"directory_to_cache", {20, 200, 576, 776}},
         {"directory_to_memory", {10, 100, 64, 164}}, {"memory_to_directory", {10, 100, 576, 676}}}};
    std::string mismatches;
    compare_hand_count(line, mismatches);
    compare_listed("oracle-misses", "dual-default", config_file("dual-default"),
                   {{"read_ops", 8}, {"write_ops", 2}, {"cache_read_hits", 1}, {"cache_write_hits", 1},
                    {"cache_data_misses", 7}, {"cache_permission_misses", 1}, {"oracle_line_private_misses", 4},
                    {"oracle_region_private_misses", 2}, {"directory_demand_lookups", 8},
                    {"memory_line_reads", 8}, {"memory_line_writes", 1}},
                   mismatches);
    check(mismatches.empty(), "hand values differ:\n" + mismatches);
}

// The oracle counters against the caches themselves (docs/metrics.md, Oracle
// counters): before each record is applied, the other agents' snapshot caches
// say whether a miss would be line- or region-private, and the totals must equal
// what Metrics counted from the events. Every test trace and the generated
// random traces run on every config of every mode, and again with an option
// that changes what caches hold: the non-inclusive filter (line, dual), the
// owner bypass (dual), and sectored entries, the region buffer and the region
// fill (region).
void oracle_properties() {
    const char* generated_env = std::getenv("DGC_REPLAY_TEST_TRACES");
    check(generated_env != nullptr && *generated_env != '\0', "DGC_REPLAY_TEST_TRACES names no generated traces");
    auto traces = files("workloads/tests", ".trace");
    std::istringstream words(generated_env);
    for (std::string path; words >> path;) traces.push_back(path);
    std::vector<std::string> configs{"configs/default.yml"};
    for (const auto* mode : {"line", "region", "dual", "software", "broadcast"}) {
        const auto more = files(std::string("configs/") + mode, ".yml");
        configs.insert(configs.end(), more.begin(), more.end());
    }
    std::uint64_t passed = 0, line_only = 0, region_private = 0;
    for (const auto& trace_path : traces)
        for (const auto& config_path : configs) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            const auto base = parse_config(config_file);
            std::vector<TraceRecord> records;
            try {
                records = parse_trace(trace_file, base);
                replay(base, records);
            } catch (const std::exception&) {
                continue; // Too many agents for the config, or a negative test.
            }
            std::vector<std::pair<std::string, Config>> variants{{"", base}};
            // A config the option does not fit (validate_config rejects it) is left out.
            const auto add = [&](const char* label, const Config& config) {
                try {
                    validate_config(config);
                    variants.emplace_back(label, config);
                } catch (const InputError&) {}
            };
            auto option = base;
            if (base.mode == Mode::Line || base.mode == Mode::Dual) {
                option.hidden_filter_buckets = 4;
                option.hidden_filter_counter_bits = 2;
                add(", non-inclusive", option);
            }
            if (base.mode == Mode::Dual) {
                option = base;
                option.owner_bypass_entries = option.owner_bypass_ways = 2;
                add(", owner bypass", option);
            }
            if (base.mode == Mode::Region && base.region_entry == RegionEntryFormat::Coarse) {
                add(", sectored", sectored_config(base));
                option = base;
                option.owner_bypass_entries = option.owner_bypass_ways = 2;
                add(", region buffer", option);
                option = base;
                option.region_fill = RegionFill::Region;
                add(", region fill", option);
            }
            for (const auto& [label, config] : variants) {
                const auto context = trace_path + " on " + config_path + label;
                CoherenceModel model(config);
                Metrics metrics(config);
                std::uint64_t misses = 0, want_line = 0, want_region = 0;
                const auto region_bytes = config.line_bytes * config.region_lines;
                for (const auto& record : records) {
                    const auto line = record.address - record.address % config.line_bytes;
                    const auto region = line - line % region_bytes;
                    bool line_held = false, region_held = false;
                    const auto& caches = model.snapshot().caches;
                    for (std::uint32_t agent = 0; agent < config.agent_count; ++agent) {
                        if (agent == record.agent) continue;
                        const auto& cache = caches[agent];
                        line_held = line_held || find_cache_slot(config, cache, line) != cache.slots.size();
                        for (auto other = region; other < region + region_bytes; other += config.line_bytes)
                            region_held = region_held || find_cache_slot(config, cache, other) != cache.slots.size();
                    }
                    StepResult result;
                    try {
                        result = model.apply(record, false);
                        metrics.observe(result);
                    } catch (const std::exception& e) {
                        throw std::runtime_error(context + " seq " + std::to_string(record.seq) + ": " + e.what());
                    }
                    const auto kind = result.events.empty() ? EventKind::ReadHit : result.events.front().kind;
                    if (kind != EventKind::DataMiss && kind != EventKind::PermissionMiss) continue;
                    ++misses;
                    want_line += !line_held;
                    want_region += !region_held;
                }
                const auto& m = metrics.model_only_counters();
                check(m.oracle_line_private_misses == want_line && m.oracle_region_private_misses == want_region,
                      context + ": oracle counters " + std::to_string(m.oracle_line_private_misses) + " / " +
                          std::to_string(m.oracle_region_private_misses) + ", caches " + std::to_string(want_line) +
                          " / " + std::to_string(want_region));
                check(want_region <= want_line && want_line <= misses, context + ": oracle bounds");
                line_only += want_line - want_region;
                region_private += want_region;
                ++passed;
            }
        }
    check(passed > 2000 && line_only > 0 && region_private > 0,
          "too few runs or private misses: " + std::to_string(passed) + " runs, " + std::to_string(line_only) +
              " line-only and " + std::to_string(region_private) + " region-private misses");
}

void miss_cause_sums() {
    std::vector<std::string> configs{"configs/default.yml"};
    for (const auto* mode : {"line", "region", "dual", "software", "broadcast"}) {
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
            const bool broadcast = config.mode == Mode::Broadcast;
            check(data_sum == c.cache_data_misses, context + ": data-miss causes");
            check(permission_sum == c.cache_permission_misses, context + ": permission-miss causes");
            check(software || broadcast ||
                      data_sum + permission_sum == c.directory_demand_lookups + m.bypass.bypassed_misses,
                  context + ": lookups");
            check(!broadcast || c.directory_demand_lookups + c.directory_release_lookups == 0,
                  context + ": broadcast lookups");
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
            if (config.mode == Mode::Line || software || broadcast)
                check(m.bypass_eligible_lookups == 0, context + ": bypass");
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

// A run's table searches: line demand, release, internal, then the region table's.
using Searches = std::array<std::uint64_t, 6>;
Searches searches(const ReplayResult& result) {
    const auto& line = result.model_only_counters->directory_line_probes;
    const auto& region = result.model_only_counters->directory_region_probes;
    return {line.demand, line.release, line.internal, region.demand, region.release, region.internal};
}

std::string text(const Searches& s) {
    std::string out;
    for (const auto value : s) out += " " + std::to_string(value);
    return out;
}

// One directed trace per class of work in docs/metrics.md (Table searches),
// with counts derived from its table before running the model.
void table_searches() {
    const auto expect = [](const std::string& name, const Config& config, const std::vector<TraceRecord>& records,
                           const Searches& want) {
        const auto result = replay(config, records);
        check(searches(result) == want, name + ": searches" + text(searches(result)) + ", hand" + text(want));
        return result;
    };
    // Three demands; the third read's victim, 0x1000, is released once.
    const std::vector<TraceRecord> three_reads{read(0, 0), read(1, 0, 0x1040), read(2, 0, 0x1080)};
    expect("line demand and release", geometry(), three_reads, {3, 1, 0, 0, 0, 0});
    auto region = geometry();
    region.mode = Mode::Region;
    expect("region demand and release", region, three_reads, {0, 0, 0, 3, 1, 0});
    region.region_entry = RegionEntryFormat::Sectored;
    expect("sectored demand and release", region, three_reads, {0, 0, 0, 3, 1, 0});
    expect("software", config_file("software-default"), three_reads, {0, 0, 0, 0, 0, 0});

    auto dual = geometry();
    dual.mode = Mode::Dual;
    // a1's read splits a0's region into a line entry; a0's write then finds
    // both entries. Every dual demand searches both tables, the split nothing more.
    const std::vector<TraceRecord> split{write(0, 0, 1), read(1, 1), write(2, 0, 2)};
    expect("dual demand", dual, split, {3, 0, 0, 3, 0, 0});
    // a0's last two reads release 0x1000, which a line entry tracks after the
    // split (1 line search), and 0x1040, which only a0's region entry covers
    // (1 line and 1 region search).
    const std::vector<TraceRecord> releases{read(0, 0), read(1, 1), read(2, 0, 0x1040), read(3, 0, 0x1080),
                                            read(4, 0, 0x10c0)};
    expect("dual release", dual, releases, {5, 2, 0, 5, 1, 0});
    // The pool counts a search for a line entry as the line table's.
    expect("pool demand", with_pool(dual, 8, 8), split, {3, 0, 0, 3, 0, 0});
    expect("pool release", with_pool(dual, 8, 8), releases, {5, 2, 0, 5, 1, 0});

    // Lazy merge with one line entry: a1 takes back the line a0 split out of
    // a1's region (0x1100, M {a1}); a1's split of a0's region evicts it, and
    // its one sharer owns region 0x1100, so it merges after one region search.
    // a1's split of a0's region 0x1200 evicts the line entry 0x1040, M {a1},
    // whose region a0 owns: unmerged, after one search.
    auto merge = geometry(4, 1);
    merge.mode = Mode::Dual;
    merge.dual_merge = DualMerge::Lazy;
    const auto merged = expect("lazy merge checks", merge,
                               {write(0, 1, 1, 0x1100), write(1, 1, 2, 0x1140), write(2, 0, 3, 0x1100),
                                write(3, 1, 4, 0x1100), write(4, 0, 5, 0x1000), write(5, 1, 6, 0x1040),
                                write(6, 0, 7, 0x1200), write(7, 1, 8, 0x1240)},
                               {8, 0, 0, 8, 0, 2});
    CHECK(merged.model_only_counters->dual_variant.line_entry_merges == 1);
    CHECK(merged.model_only_counters->dual_variant.unmerged_single_sharer_victims == 1);

    // a0's write allocates and grants a region after R = 4 line searches; its
    // read of 0x1040 is a bypassed miss, which searches nothing.
    auto bypass = dual;
    bypass.owner_bypass_entries = bypass.owner_bypass_ways = 4;
    const auto bypassed = expect("bypass grant check", bypass, {write(0, 0, 1), read(1, 0, 0x1040)},
                                 {1, 0, 4, 1, 0, 0});
    CHECK(bypassed.model_only_counters->bypass.bypassed_misses == 1);
    // With one region entry: a1's read splits and revokes a0's granted region;
    // a1's write to 0x1100 replaces it (the revoked victim's sweep: 4) and
    // checks its grant (4); a0's write to 0x1200 replaces that granted entry
    // (a sweep without searches) and checks its own grant (4).
    auto sweeping = bypass;
    sweeping.directory_region_entries = sweeping.directory_region_ways = 1;
    const auto swept = expect("bypass sweeps", sweeping,
                              {write(0, 0, 1), read(1, 1, 0x1040), write(2, 1, 2, 0x1100), write(3, 0, 3, 0x1200)},
                              {4, 0, 16, 4, 0, 0});
    CHECK(swept.model_only_counters->bypass.bypass_sweep_probes == 2);
}

// The table-search identities of docs/metrics.md with every option off, and with
// the owner bypass on every dual configuration and the region buffer on every
// region one, on every test trace and config.
void table_search_sums() {
    std::vector<std::string> configs{"configs/default.yml"};
    for (const auto* mode : {"line", "region", "dual", "software", "broadcast"}) {
        const auto more = files(std::string("configs/") + mode, ".yml");
        configs.insert(configs.end(), more.begin(), more.end());
    }
    std::size_t passed = 0, bypassed = 0;
    for (const auto& trace_path : files("workloads/tests", ".trace"))
        for (const auto& config_path : configs) {
            std::ifstream config_file(config_path);
            const auto off = parse_config(config_file);
            std::vector<Config> runs{off};
            // The region buffer searches no table: region mode's identity holds with it on.
            if (off.mode == Mode::Dual || off.mode == Mode::Region) {
                runs.push_back(off);
                runs.back().owner_bypass_entries = runs.back().owner_bypass_ways = 4;
            }
            for (const auto& config : runs) {
                std::ifstream trace_file(trace_path);
                const std::string context = trace_path + " on " + config_path +
                                            (config.owner_bypass_entries != 0 ? " with the table" : "");
                ReplayResult result;
                try {
                    result = replay(config, parse_trace(trace_file, config));
                } catch (const std::exception& e) {
                    check(std::string(e.what()).find("metrics:") == std::string::npos, context + ": " + e.what());
                    continue;
                }
                const auto& c = result.counters;
                const auto& m = *result.model_only_counters;
                const auto s = searches(result);
                const auto demand = c.directory_demand_lookups, release = c.directory_release_lookups;
                Searches want{};
                if (config.mode == Mode::Line) want = {demand, release, 0, 0, 0, 0};
                if (config.mode == Mode::Region) want = {0, 0, 0, demand, release, 0};
                if (config.mode == Mode::Dual) {
                    const auto merge_checks =
                        m.dual_variant.line_entry_merges + m.dual_variant.unmerged_single_sharer_victims;
                    // A release searches the region table only when no line entry tracks its line.
                    check(s[4] <= release, context + ": region release searches");
                    // The bypass's grant checks and revoked sweeps search all R lines each.
                    check(s[2] % config.region_lines == 0 && (s[2] != 0) == owner_bypass(config),
                          context + ": line internal searches" + text(s));
                    want = {demand, release, s[2], demand, s[4], merge_checks};
                    bypassed += owner_bypass(config) && s[2] != 0;
                }
                check(s == want, context + ": searches" + text(s) + ", expected" + text(want));
                ++passed;
            }
        }
    check(passed > 2000 && bypassed > 50,
          "too few runs: " + std::to_string(passed) + ", " + std::to_string(bypassed) + " with grant checks");
}

// docs/metrics.md, Warm-up, with hand counts for records 2 and 3 alone.
void warmup_window() {
    const std::vector<TraceRecord> records{write(0, 0, 1), read(1, 1), write(2, 1, 2), read(3, 0)};
    ReplayOptions options;
    options.warmup_records = 2;
    const auto result = replay(geometry(), records, 1, options);
    CHECK(result.completed_records == 4);
    CHECK(result.warmup.records == 2 && result.warmup.read_ops == 1 && result.warmup.write_ops == 1 &&
          result.warmup.handoff_ops == 0);
    // a1's write upgrades the S copy from its own shared grant and invalidates
    // a0's; a0's read then misses for coherence, not cold, because the miss
    // history ran through the window. The peak starts from the one entry the
    // warm-up left live, although no measured record allocates.
    const auto& c = result.counters;
    const auto& m = *result.model_only_counters;
    CHECK(c.read_ops == 1 && c.write_ops == 1 && c.cache_data_misses == 1 && c.cache_permission_misses == 1);
    CHECK(c.directory_demand_lookups == 2 && c.invalidated_lines.coherence == 1 && c.downgraded_lines == 1);
    CHECK(c.memory_line_reads == 2 && c.memory_line_writes == 1);
    CHECK(c.peak_line_entries_live == 1 && c.line_directory_evictions == 0);
    CHECK(m.data_miss_causes.cold == 0 && m.data_miss_causes.coherence == 1);
    CHECK(m.permission_miss_causes.shared_grant == 1);
    CHECK((searches(result) == Searches{2, 0, 0, 0, 0, 0}));
    // No warm-up is the default run; N must be below the record count.
    const auto all = replay(geometry(), records);
    CHECK(fields(replay(geometry(), records, 1, ReplayOptions{}).counters) == fields(all.counters));
    CHECK(all.warmup.records == 0 && all.counters.peak_line_entries_live == 1 && all.counters.read_ops == 2);
    options.warmup_records = 4;
    rejects<InputError>([&] { replay(geometry(), records, 1, options); }, "warmup_records");
    // The pool's peak also restarts from the live entries.
    auto dual = geometry();
    dual.mode = Mode::Dual;
    options.warmup_records = 1;
    const auto pooled = replay(with_pool(dual, 8, 8), {write(0, 0, 1), write(1, 0, 2)}, 1, options);
    CHECK(pooled.model_only_counters->dual_variant.pool_peak_entries_live == 1);
    // The non-inclusive filter's peak restarts from the hidden copies live at
    // the window's end: hide-search's seq 2 hides X's two copies in the warm-up.
    // The measured seq 4 hides Y (1) and its search removes 2, seq 6 releases Y
    // and hides W: the counters' sum, 1, is 2 - 1 - 1 - 1 plus the 2 left by the warm-up.
    // Every measured record ends at 1, so the peak of 2 is the window start's alone.
    auto hidden = config_file("line-evict");
    hidden.directory_line_entries = hidden.directory_line_ways = 1;
    hidden.hidden_filter_buckets = 4;
    hidden.hidden_filter_counter_bits = 2;
    std::ifstream hide_search("workloads/tests/non-inclusive-hide-search-v1.trace");
    options.warmup_records = 4;
    const auto warmed = replay(hidden, parse_trace(hide_search, hidden), 1, options);
    const auto& h = warmed.model_only_counters->hidden_filter;
    CHECK(h.hidden_victims == 2 && h.hidden_victim_copies == 2 && h.hidden_releases == 1 && h.hidden_searches == 1 &&
          h.hidden_search_holders == 1 && h.hidden_requester_copies == 1 && h.peak_hidden_copies == 2);
    CHECK((warmed.final_state.hidden_counters == std::vector<std::uint32_t>{0, 0, 1, 0}));
}

// Splits a CSV or a line of text.
std::vector<std::string> split_on(const std::string& line, char separator) {
    std::vector<std::string> parts;
    std::string part;
    std::istringstream in(line);
    while (std::getline(in, part, separator)) parts.push_back(part);
    return parts;
}

std::size_t occurrences(const std::string& text, const std::string& word) {
    std::size_t n = 0;
    for (auto at = text.find(word); at != std::string::npos; at = text.find(word, at + word.size())) ++n;
    return n;
}

// The time series and event log (docs/metrics.md) on every test trace and
// config, with a warm-up: each time-series column sums to the counter of the
// run without warm-up, and the log's messages per opcode equal its traffic.
void run_outputs() {
    const std::string header =
        "window,first_seq,last_seq,read_ops,write_ops,handoff_ops,cache_data_misses,cache_permission_misses,"
        "directory_demand_lookups,directory_release_lookups,directory_line_probes,directory_region_probes,"
        "split_line_allocations,line_directory_evictions,region_directory_evictions,probe_messages,messages,"
        "logical_bytes,line_entries_live,region_entries_live";
    std::vector<std::string> configs{"configs/default.yml"};
    for (const auto* mode : {"line", "region", "dual", "software", "broadcast"}) {
        const auto more = files(std::string("configs/") + mode, ".yml");
        configs.insert(configs.end(), more.begin(), more.end());
    }
    std::size_t passed = 0;
    for (const auto& trace_path : files("workloads/tests", ".trace"))
        for (const auto& config_path : configs) {
            std::ifstream config_file(config_path), trace_file(trace_path);
            const auto config = parse_config(config_file);
            std::vector<TraceRecord> records;
            ReplayResult base;
            try {
                records = parse_trace(trace_file, config);
                base = replay(config, records);
            } catch (const std::exception&) {
                continue;
            }
            const std::string context = trace_path + " on " + config_path;
            std::ostringstream series, log;
            ReplayOptions options;
            options.warmup_records = records.size() > 1 ? 1 : 0;
            options.timeseries_every = 3;
            options.timeseries = &series;
            options.event_log = &log;
            const auto measured = replay(config, records, 1, options);
            check(measured.warmup.records == options.warmup_records, context + ": warm-up");
            const auto& c = base.counters;
            const auto& v = base.v4_counters;
            const auto sum = [](const TableSearches& s) { return s.demand + s.release + s.internal; };
            std::uint64_t probes = 0, messages = 0, logical = 0;
            for (const auto op : {Opcode::ProbeS, Opcode::ProbeI})
                for (const auto& t : v.traffic_by_opcode[static_cast<std::size_t>(op)]) probes += t.messages;
            for (const auto& t : v.traffic_by_link) {
                messages += t.messages;
                logical += t.logical_bytes;
            }
            const std::vector<std::uint64_t> totals{
                c.read_ops, c.write_ops, c.handoff_ops, c.cache_data_misses, c.cache_permission_misses,
                c.directory_demand_lookups, c.directory_release_lookups,
                sum(base.model_only_counters->directory_line_probes),
                sum(base.model_only_counters->directory_region_probes), c.split_line_allocations,
                c.line_directory_evictions, c.region_directory_evictions, probes, messages, logical};
            const auto rows = split_on(series.str(), '\n');
            check(!rows.empty() && rows[0] == header, context + ": time-series header");
            check(rows.size() == 1 + (records.size() + 2) / 3, context + ": time-series rows");
            std::vector<std::uint64_t> sums(totals.size());
            std::vector<std::uint64_t> last;
            for (std::size_t i = 1; i < rows.size(); ++i) {
                std::vector<std::uint64_t> row;
                for (const auto& cell : split_on(rows[i], ',')) row.push_back(std::stoull(cell));
                check(row.size() == 20 && row[0] == i - 1 && row[1] == 3 * (i - 1) &&
                          row[2] == std::min<std::uint64_t>(3 * i, records.size()) - 1,
                      context + ": window " + rows[i]);
                for (std::size_t k = 0; k < totals.size(); ++k) sums[k] += row[3 + k];
                last = row;
            }
            check(sums == totals, context + ": time-series sums");
            if (!last.empty()) {
                const auto& state = base.final_state;
                std::uint64_t line_live = 0, region_live = 0;
                for (const auto& e : state.directory) (config.mode == Mode::Region ? region_live : line_live) += e.valid;
                for (const auto& e : state.dual_regions) region_live += e.valid;
                check(last[18] == line_live && last[19] == region_live, context + ": live entries");
            }
            const auto lines = split_on(log.str(), '\n');
            check(lines.size() == records.size(), context + ": event-log lines");
            for (std::size_t i = 0; i < lines.size(); ++i)
                check(lines[i].compare(0, 8 + std::to_string(i).size(), "{\"seq\":" + std::to_string(i) + ",") == 0,
                      context + ": event-log seq");
            for (std::size_t op = 0; op < opcode_count; ++op) {
                std::uint64_t sent = 0;
                for (const auto& t : v.traffic_by_opcode[op]) sent += t.messages;
                check(occurrences(log.str(), std::string("{\"opcode\":\"") + opcode_names[op] + "\"") == sent,
                      context + ": event-log " + opcode_names[op]);
            }
            ++passed;
        }
    check(passed > 2000, "too few runs: " + std::to_string(passed));
    std::ostringstream unused;
    ReplayOptions no_output;
    no_output.timeseries_every = 2;
    rejects<InputError>([&] { replay(geometry(), {read(0, 0)}, 1, no_output); }, "timeseries_every");
    std::vector<TraceRecord> long_trace;
    for (std::uint32_t seq = 0; seq <= event_log_record_limit; ++seq) long_trace.push_back(read(seq, 0));
    ReplayOptions logged;
    logged.event_log = &unused;
    rejects<InputError>([&] { replay(geometry(), long_trace, 1, logged); }, "event log");
    long_trace.pop_back();
    CHECK(replay(geometry(), long_trace, 1000, logged).completed_records == event_log_record_limit);
}

// Exact event-log lines, written from docs/metrics.md before running the model.
void event_log_lines() {
    const auto logged = [](const Config& config, const std::vector<TraceRecord>& records) {
        std::ostringstream log;
        ReplayOptions options;
        options.event_log = &log;
        replay(config, records, 1, options);
        return split_on(log.str(), '\n');
    };
    // Directory 2, memory 3 with two agents.
    const auto message = [](const char* opcode, int source, int destination, const char* scope, int payload,
                            int requester, const char* flags = "") {
        return std::string("{\"opcode\":\"") + opcode + "\",\"source\":" + std::to_string(source) +
               ",\"destination\":" + std::to_string(destination) + ",\"address\":4096,\"scope\":\"" + scope +
               "\",\"cause\":\"coherence\",\"payload_bytes\":" + std::to_string(payload) + ",\"transaction\":[" +
               std::to_string(requester) + ",0],\"flags\":[" + flags + "]}";
    };
    const auto lines = logged(geometry(), {write(0, 0, 1), read(1, 1)});
    CHECK(lines.size() == 2);
    CHECK(lines[0] == "{\"seq\":0,\"agent\":0,\"op\":\"WRITE\",\"address\":4096,\"outcome\":\"data_miss\","
                      "\"miss_cause\":\"cold\",\"messages\":[" +
                          message("GetM", 0, 2, "line", 0, 0) + "," + message("MemRead", 2, 3, "line", 0, 0) + "," +
                          message("MemData", 3, 2, "line", 64, 0) + "," + message("GrantM", 2, 0, "line", 64, 0) +
                          "," + message("Commit", 0, 2, "line", 0, 0) + "," +
                          message("CommitAck", 2, 0, "line", 0, 0) +
                          "],\"entries\":[{\"table\":\"line\",\"slot\":0,\"entry\":{\"type\":\"line\",\"base\":4096,"
                          "\"state\":\"M\",\"mask\":1}}]}");
    CHECK(lines[1] == "{\"seq\":1,\"agent\":1,\"op\":\"READ\",\"address\":4096,\"outcome\":\"data_miss\","
                      "\"miss_cause\":\"cold\",\"messages\":[" +
                          message("GetS", 1, 2, "line", 0, 1) + "," + message("ProbeS", 2, 0, "line", 0, 1) + "," +
                          message("ProbeData", 0, 2, "line", 64, 1) + "," + message("MemWrite", 2, 3, "line", 64, 1) +
                          "," + message("MemAck", 3, 2, "line", 0, 1) + "," + message("ProbeDone", 0, 2, "line", 0, 1) +
                          "," + message("MemRead", 2, 3, "line", 0, 1) + "," + message("MemData", 3, 2, "line", 64, 1) +
                          "," + message("GrantS", 2, 1, "line", 64, 1) + "," + message("Commit", 1, 2, "line", 0, 1) +
                          "," + message("CommitAck", 2, 1, "line", 0, 1) +
                          "],\"entries\":[{\"table\":\"line\",\"slot\":0,\"entry\":{\"type\":\"line\",\"base\":4096,"
                          "\"state\":\"S\",\"mask\":3}}]}");
    // A coarse region probe and its ProbeDone have REGION scope.
    auto region = geometry();
    region.mode = Mode::Region;
    const auto region_lines = logged(region, {write(0, 0, 1), read(1, 1)});
    CHECK(region_lines[1].find(message("ProbeS", 2, 0, "region", 0, 1)) != std::string::npos);
    CHECK(region_lines[1].find(message("ProbeDone", 0, 2, "region", 0, 1)) != std::string::npos);
    CHECK(region_lines[1].find("{\"type\":\"region\",\"base\":4096,\"state\":\"S\",\"mask\":3}") != std::string::npos);
    // The release of a region's only line carries the last-line bit.
    const auto released = logged(region, {read(0, 0), read(1, 0, 0x1100), read(2, 0, 0x1200)});
    CHECK(released[2].find("{\"opcode\":\"PutS\",\"source\":0,\"destination\":2,\"address\":4096,\"scope\":\"line\","
                           "\"cause\":\"cache_replacement\",\"payload_bytes\":0,\"transaction\":[0,2],"
                           "\"flags\":[\"last_line\"]}") != std::string::npos);
    CHECK(released[2].find("{\"table\":\"region\",\"slot\":0,\"entry\":null}") != std::string::npos);
    region.region_entry = RegionEntryFormat::Sectored;
    CHECK(logged(region, {write(0, 0, 1)})[0].find(
              "{\"table\":\"region\",\"slot\":0,\"entry\":{\"type\":\"region\",\"base\":4096,\"lines\":["
              "{\"mask\":1,\"m\":true},{\"mask\":0,\"m\":false},{\"mask\":0,\"m\":false},{\"mask\":0,\"m\":false}]}}") !=
          std::string::npos);
    // A region fill line's read goes from the agent to memory, after the
    // CommitAck, under the agent's next transaction ID: G1 takes the free way,
    // and G2 and G3 would evict G0.
    auto fill = geometry();
    fill.mode = Mode::Region;
    fill.region_fill = RegionFill::Region;
    const auto filled = logged(fill, {write(0, 0, 1)})[0];
    const auto fill_read = filled.find("{\"opcode\":\"MemRead\",\"source\":0,\"destination\":3,\"address\":4160,"
                                       "\"scope\":\"line\",\"cause\":\"prefetch\",\"payload_bytes\":0,"
                                       "\"transaction\":[0,1],\"flags\":[]},{\"opcode\":\"MemData\",\"source\":3,"
                                       "\"destination\":0,\"address\":4160,\"scope\":\"line\",\"cause\":\"prefetch\","
                                       "\"payload_bytes\":64,\"transaction\":[0,1],\"flags\":[]}]");
    CHECK(fill_read != std::string::npos && filled.find(message("CommitAck", 2, 0, "line", 0, 0)) < fill_read);
    // Dual and pool region entries; with the bypass, the grant bit, a bypass
    // read straight from memory, the revoke bit and a sweep.
    auto dual = geometry();
    dual.mode = Mode::Dual;
    CHECK(logged(with_pool(dual, 8, 8), {write(0, 0, 1)})[0].find(
              "{\"table\":\"pool\",\"slot\":0,\"entry\":{\"type\":\"region\",\"base\":4096,\"owner\":0,\"presence\":1,"
              "\"bypass\":\"none\"}}") != std::string::npos);
    auto bypass = dual;
    bypass.owner_bypass_entries = bypass.owner_bypass_ways = 4;
    bypass.directory_region_entries = bypass.directory_region_ways = 1;
    const auto swept = logged(bypass, {write(0, 0, 1), read(1, 0, 0x1040), read(2, 1, 0x1080), write(3, 1, 2, 0x1100)});
    CHECK(swept[0].find(message("GrantM", 2, 0, "line", 64, 0, "\"grant\"")) != std::string::npos);
    CHECK(swept[0].find("\"presence\":1,\"bypass\":\"granted\"") != std::string::npos);
    CHECK(swept[1].find("{\"opcode\":\"MemRead\",\"source\":0,\"destination\":3,\"address\":4160") != std::string::npos);
    CHECK(swept[1].find("{\"opcode\":\"MemData\",\"source\":3,\"destination\":0,\"address\":4160") != std::string::npos);
    CHECK(swept[1].find("\"entries\":[]") != std::string::npos);
    CHECK(swept[2].find("{\"opcode\":\"ProbeS\",\"source\":2,\"destination\":0,\"address\":4224,\"scope\":\"line\","
                        "\"cause\":\"coherence\",\"payload_bytes\":0,\"transaction\":[1,0],\"flags\":[\"revoke\"]}") !=
          std::string::npos);
    // The split target 0x1080 was unseen, so its presence bit stays clear.
    CHECK(swept[2].find("\"presence\":1,\"bypass\":\"revoked\"") != std::string::npos);
    CHECK(swept[3].find("{\"opcode\":\"ProbeI\",\"source\":2,\"destination\":0,\"address\":4096,\"scope\":\"region\","
                        "\"cause\":\"directory_replacement\",\"payload_bytes\":0,\"transaction\":[1,1],"
                        "\"flags\":[\"sweep\"]}") != std::string::npos);
    CHECK(swept[3].find("{\"opcode\":\"ProbeDone\",\"source\":0,\"destination\":2,\"address\":4096,"
                        "\"scope\":\"region\"") != std::string::npos);
    // Non-inclusive: X S{0, 1} is hidden by the agent 1's read of 0x1040; agent
    // 0's write to its S copy is a GetM with the held bit, and the search's
    // ProbeDone from agent 1, which held X, carries it too.
    auto hidden = geometry(2, 1);
    hidden.hidden_filter_buckets = 4;
    hidden.hidden_filter_counter_bits = 2;
    const auto held = logged(hidden, {read(0, 0), read(1, 1), read(2, 1, 0x1040), write(3, 0, 1)});
    CHECK(held[2].find("\"opcode\":\"ProbeI\"") == std::string::npos);
    CHECK(held[3].find("{\"opcode\":\"GetM\",\"source\":0,\"destination\":2,\"address\":4096,\"scope\":\"line\","
                       "\"cause\":\"coherence\",\"payload_bytes\":0,\"transaction\":[0,1],\"flags\":[\"held\"]}") !=
          std::string::npos);
    CHECK(held[3].find("{\"opcode\":\"ProbeDone\",\"source\":1,\"destination\":2,\"address\":4096,\"scope\":\"line\","
                       "\"cause\":\"coherence\",\"payload_bytes\":0,\"transaction\":[0,1],\"flags\":[\"held\"]}") !=
          std::string::npos);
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
        {"oracle-traces", oracle_trace_replay}, {"oracle-properties", oracle_properties},
        {"bypass-traces", bypass_trace_replay}, {"bypass-properties", bypass_properties},
        {"sectored-traces", sectored_trace_replay}, {"sectored-properties", sectored_properties},
        {"region-buffer-traces", region_buffer_trace_replay}, {"region-buffer-properties", region_buffer_properties},
        {"region-buffer-equivalence", region_buffer_equivalence},
        {"region-fill-traces", region_fill_trace_replay}, {"region-fill-properties", region_fill_properties},
        {"dual-variant-traces", dual_variant_trace_replay}, {"dual-variant-properties", dual_variant_properties},
        {"pool-hash-traces", pool_hash_trace_replay},
        {"region-probe-traces", region_probe_trace_replay}, {"region-probe-properties", region_probe_properties},
        {"broadcast-traces", broadcast_trace_replay}, {"broadcast-equivalence", broadcast_equivalence},
        {"resync-traces", resync_trace_replay}, {"resync-properties", resync_properties},
        {"split-filter-traces", split_filter_trace_replay}, {"split-filter-properties", split_filter_properties},
        {"bloom-traces", bloom_trace_replay}, {"bloom-properties", bloom_properties},
        {"non-inclusive-traces", non_inclusive_trace_replay}, {"non-inclusive-properties", non_inclusive_properties},
        {"table-searches", table_searches}, {"table-search-sums", table_search_sums},
        {"warmup", warmup_window}, {"run-outputs", run_outputs}, {"event-log-lines", event_log_lines}};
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
