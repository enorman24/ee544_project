#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <functional>
#include <iostream>
#include <string>
#include <utility>

namespace {
using namespace dgc;
unsigned checks = 0;
void check(bool condition, const std::string& text) {
    ++checks;
    if (!condition) throw std::runtime_error(text);
}
#define CHECK(condition) check((condition), #condition)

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
                 std::uint64_t size = 8) {
    return {seq, agent, Op::Read, address, size, std::nullopt, std::nullopt};
}
TraceRecord write(std::uint32_t seq, std::uint32_t agent, std::uint64_t value,
                  std::uint64_t address = 0x1000, std::uint64_t size = 8) {
    return {seq, agent, Op::Write, address, size, value, std::nullopt};
}
template<class Error> void rejects(const std::function<void()>& action, const std::string& context) {
    try { action(); }
    catch (const Error& e) {
        check(std::string(e.what()).find(context) != std::string::npos,
              std::string("missing error context: ") + e.what());
        return;
    }
    throw std::runtime_error("did not reject: " + context);
}
const CacheLine& cached(const ModelSnapshot& s, unsigned agent, std::uint64_t line = 0x1000) {
    for (const auto& slot : s.caches.at(agent).slots)
        if (slot.state != CacheState::I && slot.line == line) return slot;
    throw std::runtime_error("missing cache line");
}
const DirectoryEntry& entry(const ModelSnapshot& s, std::uint64_t line = 0x1000) {
    for (const auto& slot : s.directory) if (slot.valid && slot.base == line) return slot;
    throw std::runtime_error("missing directory entry");
}
std::size_t count(const StepResult& r, EventKind kind) {
    return static_cast<std::size_t>(std::count_if(r.events.begin(), r.events.end(),
        [=](const Event& e) { return e.kind == kind; }));
}
std::size_t position(const StepResult& r, EventKind kind) {
    for (std::size_t i = 0; i < r.events.size(); ++i) if (r.events[i].kind == kind) return i;
    throw std::runtime_error("missing event");
}
const Event& event(const StepResult& r, EventKind kind) { return r.events.at(position(r, kind)); }
const Bytes first_value{0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
const Bytes second_value{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};

void cold_and_validation() {
    const auto cfg = geometry();
    CoherenceModel model(cfg);
    auto s = model.snapshot();
    CHECK(s.memory.empty() && s.next_seq == 0);
    CHECK(s.caches[0].slots.size() == 2 && s.directory.size() == 4);
    CHECK(s.next_transaction_id[0] == 0 && s.next_transaction_id[1] == 0);
    CHECK(s.dual_regions.empty() && s.dual_region_replacement.next_way.empty());
    validate_snapshot(cfg, s);
    // Software mode has no directory, and the protocol options are inactive there.
    auto software = cfg;
    software.mode = Mode::Software;
    software.dirty_transfer = DirtyTransfer::Forward;
    software.upgrade_grant = UpgradeGrant::Permission;
    software.clean_eviction = CleanEviction::Silent;
    CoherenceModel software_model(software);
    CHECK(software_model.snapshot().directory.empty() && software_model.snapshot().dual_regions.empty());
    validate_snapshot(software, software_model.snapshot());
    // The model runs every protocol option in every hardware mode.
    for (const auto mode : {Mode::Line, Mode::Region, Mode::Dual}) {
        auto options = software;
        options.mode = mode;
        validate_snapshot(options, CoherenceModel(options).snapshot());
    }
    // More agents, per-role cache sizes, sets and tree_plru all run. Caches of 2
    // and 4 lines with 2 ways have 1 and 2 sets; the tables have 2 sets each.
    auto wide = cfg;
    wide.mode = Mode::Dual;
    wide.agent_count = 4;
    wide.cpu_agents = 2;
    wide.accel_cache_lines = 4;
    wide.cache_ways = wide.directory_line_ways = wide.directory_region_ways = 2;
    wide.replacement = Replacement::TreePlru;
    const auto w = CoherenceModel(wide).snapshot();
    CHECK(w.caches.size() == 4 && w.next_transaction_id.size() == 4);
    CHECK(w.caches[1].slots.size() == 2 && w.caches[2].slots.size() == 4);
    CHECK(w.caches[1].replacement.tree.size() == 1 && w.caches[2].replacement.tree.size() == 2);
    CHECK(w.caches[2].replacement.next_way.empty());
    CHECK(w.directory_replacement.tree.size() == 2 && w.dual_region_replacement.tree.size() == 2);
    validate_snapshot(wide, w);
    // With every agent a CPU the accelerator size is inactive.
    auto all_cpus = cfg;
    all_cpus.cpu_agents = 2;
    all_cpus.accel_cache_lines = 4;
    CHECK(CoherenceModel(all_cpus).snapshot().caches[1].slots.size() == cfg.cpu_cache_lines);
    rejects<InputError>([&] { model.apply(read(1, 0)); }, "seq");
    rejects<InputError>([&] { model.apply(write(0, 0, 256, 0, 1)); }, "seq 0");
    CHECK(model.snapshot().next_seq == 0 && model.snapshot().memory.empty());
    auto result = model.apply(read(0, 0));
    CHECK(result.seq == 0 && result.agent == 0 && result.op == Op::Read);
    CHECK(result.read_bytes == Bytes(8, 0));
    CHECK(event(result, EventKind::GetS).transaction->id == 0);
    CHECK(position(result, EventKind::MemRead) < position(result, EventKind::GrantS));
    CHECK(position(result, EventKind::Commit) < position(result, EventKind::CommitAck));
    CHECK(result.events.back().kind == EventKind::CommitAck);
    CHECK(event(result, EventKind::DirectoryAllocate).table == DirectoryTable::Line);
    CHECK(entry(model.snapshot()).state == DirectoryState::S);
    CHECK(cached(model.snapshot(), 0).state == CacheState::S);
    model.apply(write(1, 0, 7));
    model.reset();
    s = model.snapshot();
    CHECK(s.memory.empty() && s.next_seq == 0 && s.directory_replacement.next_way[0] == 0);
    CHECK(s.next_transaction_id[0] == 0 && s.caches[0].replacement.next_way[0] == 0);
    for (const auto& cache : s.caches) for (const auto& slot : cache.slots)
        CHECK(slot.state == CacheState::I && !slot.dirty);
    for (const auto& slot : s.directory) CHECK(!slot.valid);
    CHECK(model.apply(read(0, 1)).read_bytes == Bytes(8, 0));
}

void private_hits_and_upgrade() {
    CoherenceModel model(geometry());
    model.apply(read(0, 0));
    const auto before = model.snapshot();
    auto hit = model.apply(read(1, 0));
    CHECK(hit.events.size() == 1 && hit.events[0].kind == EventKind::ReadHit);
    CHECK(!hit.events[0].transaction);
    const auto upgrade = model.apply(write(2, 0, 0x1122334455667788ULL));
    CHECK(count(upgrade, EventKind::PermissionMiss) == 1);
    CHECK(count(upgrade, EventKind::MemRead) == 1 && count(upgrade, EventKind::ProbeI) == 0);
    CHECK(event(upgrade, EventKind::GrantM).data_source == DataSource::Memory);
    CHECK(event(upgrade, EventKind::GetM).transaction->id == 1);
    CHECK(model.snapshot().caches[0].replacement.next_way[0] == before.caches[0].replacement.next_way[0]);
    CHECK(model.snapshot().directory_replacement.next_way[0] == before.directory_replacement.next_way[0]);
    hit = model.apply(write(3, 0, 0xaabb, 0x1002, 2));
    CHECK(hit.events.size() == 1 && hit.events[0].kind == EventKind::WriteHit);
    CHECK(hit.read_bytes.empty());
    const auto result = model.apply(read(4, 0));
    CHECK((result.read_bytes == Bytes{0x88, 0x77, 0xbb, 0xaa, 0x44, 0x33, 0x22, 0x11}));
    const auto s = model.snapshot();
    CHECK(cached(s, 0).dirty && cached(s, 0).state == CacheState::M);
    CHECK(s.memory.empty()); // Dirty private stores have not reached memory.
    CHECK(s.next_transaction_id[0] == 2);
    CHECK(cached(s, 0).data[8] == 0 && cached(s, 0).data[63] == 0);
}

void dirty_sharing_and_handoff() {
    CoherenceModel model(geometry());
    model.apply(write(0, 0, 0x1122334455667788ULL));
    CHECK(model.apply(read(1, 0)).read_bytes == first_value);
    const auto before = model.snapshot();
    const auto handoff = model.apply({2, 0, Op::Handoff, 0x1000, 64, std::nullopt, 1});
    CHECK(handoff.events.empty() && handoff.read_bytes.empty());
    CHECK(model.snapshot().next_transaction_id == before.next_transaction_id);
    CHECK(model.snapshot().memory.empty() && cached(model.snapshot(), 0).dirty);
    const auto shared = model.apply(read(3, 1));
    CHECK(shared.read_bytes == first_value);
    CHECK(position(shared, EventKind::ProbeData) < position(shared, EventKind::MemWrite));
    CHECK(position(shared, EventKind::MemAck) < position(shared, EventKind::MemRead));
    CHECK(position(shared, EventKind::ProbeDone) < position(shared, EventKind::GrantS));
    CHECK(count(shared, EventKind::Invalidate) == 0 && count(shared, EventKind::Downgrade) == 1);
    CHECK(event(shared, EventKind::ProbeDone).agent == 0);
    CHECK(event(shared, EventKind::ProbeDone).transaction->requester == 1);
    CHECK(event(shared, EventKind::ProbeDone).transaction->id == 0);
    auto s = model.snapshot();
    CHECK(s.next_transaction_id[0] == 1 && s.next_transaction_id[1] == 1);
    CHECK(entry(s).mask == 3 && entry(s).state == DirectoryState::S);
    CHECK(!cached(s, 0).dirty && !cached(s, 1).dirty);
    CHECK(s.memory.at(0x1000) == cached(s, 0).data);
    const auto upgrade = model.apply(write(4, 1, 0x8877665544332211ULL));
    CHECK(count(upgrade, EventKind::Invalidate) == 1 && count(upgrade, EventKind::MemWrite) == 0);
    CHECK(position(upgrade, EventKind::ProbeDone) < position(upgrade, EventKind::GrantM));
    CHECK(count(upgrade, EventKind::MemRead) == 1);
    s = model.snapshot();
    CHECK(entry(s).state == DirectoryState::M && entry(s).mask == 2);
    CHECK(s.caches[0].slots[0].state == CacheState::I && cached(s, 1).dirty);
    model.apply({5, 1, Op::Handoff, 0x1000, 64, std::nullopt, 0});
    CHECK(model.apply(read(6, 0)).read_bytes == second_value);
    validate_snapshot(geometry(), model.snapshot());
}

void shared_read_and_dirty_writer() {
    CoherenceModel model(geometry());
    model.apply(read(0, 0));
    auto shared = model.apply(read(1, 1));
    CHECK(shared.read_bytes == Bytes(8, 0));
    CHECK(count(shared, EventKind::ProbeS) == 0 && count(shared, EventKind::ProbeI) == 0);
    CHECK(entry(model.snapshot()).mask == 3);
    model.apply(write(2, 0, 0x1122334455667788ULL));
    const auto writer = model.apply(write(3, 1, 0xaabb, 0x1000, 2));
    CHECK(count(writer, EventKind::DataMiss) == 1);
    CHECK(position(writer, EventKind::MemAck) < position(writer, EventKind::MemRead));
    CHECK(count(writer, EventKind::ProbeI) == 1 && count(writer, EventKind::ProbeS) == 0);
    CHECK(event(writer, EventKind::DirtyWriteback).cause == Cause::Coherence);
    CHECK((model.apply(read(4, 1)).read_bytes == Bytes{0xbb, 0xaa, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11}));
    CHECK(entry(model.snapshot()).mask == 2);
}

void cache_releases() {
    CoherenceModel model(geometry(1, 2));
    model.apply(write(0, 0, 0x1122334455667788ULL));
    const auto replacement = model.apply(read(1, 0, 0x1040));
    CHECK(event(replacement, EventKind::PutM).transaction->id == 1);
    CHECK(event(replacement, EventKind::GetS).transaction->id == 2);
    CHECK(position(replacement, EventKind::MemAck) < position(replacement, EventKind::ReleaseAck));
    CHECK(position(replacement, EventKind::ReleaseAck) < position(replacement, EventKind::GetS));
    CHECK(event(replacement, EventKind::MemWrite).line == 0x1000);
    CHECK(event(replacement, EventKind::MemWrite).cause == Cause::CacheReplacement);
    CHECK(count(replacement, EventKind::ProbeI) == 0);
    const auto reload = model.apply(read(2, 0));
    CHECK(reload.read_bytes == first_value);
    CHECK(count(reload, EventKind::PutS) == 1 && count(reload, EventKind::MemWrite) == 0);
    CHECK(model.snapshot().next_transaction_id[0] == 5);
    validate_snapshot(geometry(1, 2), model.snapshot());
}

void inclusive_directory_replacement() {
    CoherenceModel model(geometry(2, 1));
    model.apply(write(0, 0, 0x1122334455667788ULL));
    const auto replacement = model.apply(read(1, 1, 0x1040));
    CHECK(event(replacement, EventKind::ProbeI).agent == 0);
    CHECK(event(replacement, EventKind::ProbeI).cause == Cause::DirectoryReplacement);
    CHECK(event(replacement, EventKind::MemWrite).line == 0x1000);
    CHECK(event(replacement, EventKind::MemWrite).cause == Cause::DirectoryReplacement);
    CHECK(position(replacement, EventKind::ProbeDone) < position(replacement, EventKind::MemRead));
    CHECK(count(replacement, EventKind::PutM) == 0);
    CHECK(event(replacement, EventKind::DirectoryEvict).table == DirectoryTable::Line);
    auto s = model.snapshot();
    CHECK(s.caches[0].slots[0].state == CacheState::I);
    CHECK(s.next_transaction_id[0] == 1 && s.next_transaction_id[1] == 1);
    CHECK(entry(s, 0x1040).mask == 2);
    CHECK(model.apply(read(2, 0)).read_bytes == first_value);
    validate_snapshot(geometry(2, 1), model.snapshot());
}

void invariant_rejections() {
    const auto cfg = geometry();
    CoherenceModel model(cfg);
    model.apply(read(0, 0));
    const auto valid = model.snapshot();
    const auto broken = [&](const std::function<void(ModelSnapshot&)>& change) {
        auto s = valid;
        change(s);
        rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "invariant");
    };
    broken([](auto& s) { s.caches[0].slots[0].dirty = true; });
    broken([](auto& s) { s.caches[0].slots[0].data[0] = 1; });
    broken([](auto& s) { s.directory[0].valid = false; });
    broken([](auto& s) { s.directory[0].mask = 0; });
    broken([](auto& s) { s.directory[0].mask = 4; });
    broken([](auto& s) { s.directory[0].mask = 3; });
    broken([](auto& s) { s.caches[0].slots[0] = CacheLine{}; });
    broken([](auto& s) { s.directory[1] = s.directory[0]; });
    broken([](auto& s) { s.caches[0].slots[1] = s.caches[0].slots[0]; });
    broken([](auto& s) { s.caches[0].replacement.next_way[0] = 2; });
    broken([](auto& s) { s.directory_replacement.next_way[0] = 4; });
    broken([](auto& s) { s.caches[0].slots[0].state = CacheState::M; });
    broken([](auto& s) { s.memory[0x1000] = Bytes(63, 0); });
    // Snapshot is a copy: corrupting it must not alter the live model.
    CHECK(model.apply(read(1, 0)).read_bytes == Bytes(8, 0));
}

void region_registration() {
    auto cfg = geometry();
    cfg.mode = Mode::Region;
    cfg.directory_region_entries = cfg.directory_region_ways = 2;
    CoherenceModel line_model(geometry());
    line_model.apply(read(0, 0, 0x1040));
    auto s = line_model.snapshot();
    s.directory.resize(2);
    s.directory[0].base = 0x1000;
    validate_snapshot(cfg, s); // Coverage is by region, while cache tags stay lines.
    s.directory[0].mask = 3;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "registered agent has no cached line");
    s.directory[0].mask = 1;
    s.directory[0].base = 0x1040;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "aligned unit");
}

Config region_geometry(std::uint64_t cache = 4, std::uint64_t regions = 2) {
    auto cfg = geometry(cache);
    cfg.mode = Mode::Region;
    cfg.directory_region_entries = cfg.directory_region_ways = regions;
    return cfg;
}

// Keep the architectural data check independent of coarse permission checks.
struct RegionRun {
    Config config;
    CoherenceModel model;
    ByteScoreboard board;
    explicit RegionRun(Config cfg = region_geometry()) : config(cfg), model(cfg), board(cfg) {}
    StepResult apply(const TraceRecord& r) {
        auto result = model.apply(r);
        board.observe(r, result, model.snapshot());
        return result;
    }
    ModelSnapshot snapshot() const { return model.snapshot(); }
};

std::vector<std::uint64_t> addresses(const StepResult& r, EventKind kind) {
    std::vector<std::uint64_t> result;
    for (const auto& e : r.events) if (e.kind == kind) result.push_back(e.line);
    return result;
}

void region_sharing_and_boundaries() {
    RegionRun run;
    CHECK(run.snapshot().directory.size() == 2 && run.snapshot().dual_regions.empty());
    CHECK(event(run.apply(read(0, 0, 0x1000)), EventKind::DirectoryAllocate).table == DirectoryTable::Region);
    const auto sharing = run.apply(read(1, 1, 0x10c0));
    CHECK(count(sharing, EventKind::ProbeS) == 0 && count(sharing, EventKind::ProbeI) == 0);
    CHECK(entry(run.snapshot()).mask == 3);
    CHECK(entry(run.snapshot()).state == DirectoryState::S);
    CHECK(run.snapshot().directory_replacement.next_way[0] == 1);
    run.apply(read(2, 1, 0x1100));
    CHECK(entry(run.snapshot(), 0x1100).mask == 2);
    CHECK(run.snapshot().directory_replacement.next_way[0] == 0);
    run.model.reset();
    CHECK(run.snapshot().directory.size() == 2 && run.snapshot().directory_replacement.next_way[0] == 0);
}

void region_ordered_probes() {
    RegionRun run;
    run.apply(write(0, 0, 0x33, 0x10c0));
    run.apply(write(1, 0, 0x11, 0x1000)); // Slot order differs from address order.
    const auto sharing = run.apply(read(2, 1, 0x1040));
    CHECK(addresses(sharing, EventKind::ProbeS) == std::vector<std::uint64_t>{0x1000});
    CHECK(addresses(sharing, EventKind::ProbeDone) == std::vector<std::uint64_t>{0x1000});
    const std::vector<std::uint64_t> lines{0x1000, 0x10c0};
    CHECK(addresses(sharing, EventKind::ProbeData) == lines);
    CHECK(addresses(sharing, EventKind::MemWrite) == lines);
    CHECK(addresses(sharing, EventKind::Downgrade) == lines);
    CHECK(event(sharing, EventKind::MemRead).line == 0x1040);
    CHECK(position(sharing, EventKind::ProbeDone) < position(sharing, EventKind::MemRead));
    CHECK(cached(run.snapshot(), 0, 0x1000).state == CacheState::S);
    CHECK(!cached(run.snapshot(), 0, 0x10c0).dirty);
    const auto writing = run.apply(write(3, 1, 0x22, 0x1080));
    CHECK(addresses(writing, EventKind::ProbeI) == std::vector<std::uint64_t>{0x1000});
    CHECK(addresses(writing, EventKind::Invalidate) == lines);
    CHECK(count(writing, EventKind::ProbeData) == 0);
    CHECK(event(writing, EventKind::GrantM).line == 0x1080);
    CHECK(cached(run.snapshot(), 1, 0x1040).state == CacheState::M);
    CHECK(!cached(run.snapshot(), 1, 0x1040).dirty);
}

void region_upgrade_promotion() {
    for (const bool target_present : {true, false}) {
        RegionRun run;
        run.apply(read(0, 0, 0x1000));
        run.apply(read(1, 0, 0x1040));
        run.apply(read(2, 1, 0x10c0));
        const auto target = target_present ? 0x1000 : 0x1080;
        const auto upgraded = run.apply(write(3, 0, 0x55, target));
        CHECK(count(upgraded, target_present ? EventKind::PermissionMiss : EventKind::DataMiss) == 1);
        CHECK(count(upgraded, EventKind::ProbeI) == 1);
        CHECK(addresses(upgraded, EventKind::Invalidate) == std::vector<std::uint64_t>{0x10c0});
        CHECK(cached(run.snapshot(), 0, 0x1040).state == CacheState::M);
        CHECK(!cached(run.snapshot(), 0, 0x1040).dirty);
        CHECK(cached(run.snapshot(), 0, target).dirty);
        const auto hit = run.apply(write(4, 0, 0x66, 0x1040));
        CHECK(count(hit, EventKind::WriteHit) == 1 && count(hit, EventKind::GetM) == 0);
        CHECK(entry(run.snapshot()).state == DirectoryState::M && entry(run.snapshot()).mask == 1);
    }
}

void region_owner_miss() {
    RegionRun run;
    run.apply(write(0, 0, 0x11));
    const auto missing = run.apply(read(1, 0, 0x1040));
    CHECK(count(missing, EventKind::GetS) == 1 && count(missing, EventKind::GrantM) == 1);
    CHECK(count(missing, EventKind::ProbeS) == 0 && count(missing, EventKind::ProbeI) == 0);
    CHECK(event(missing, EventKind::MemRead).line == 0x1040);
    CHECK(cached(run.snapshot(), 0, 0x1000).dirty);
    CHECK(!cached(run.snapshot(), 0, 0x1040).dirty);
    CHECK(cached(run.snapshot(), 0, 0x1040).state == CacheState::M);
    CHECK(count(run.apply(write(2, 0, 0x22, 0x1040)), EventKind::WriteHit) == 1);
}

void region_release_rules() {
    RegionRun run(region_geometry(2, 3));
    run.apply(write(0, 0, 0x11, 0x1000));
    run.apply(write(1, 0, 0x22, 0x1040));
    auto released = run.apply(read(2, 0, 0x1100));
    CHECK(count(released, EventKind::PutM) == 1);
    CHECK(entry(run.snapshot()).mask == 1 && entry(run.snapshot()).state == DirectoryState::M);
    CHECK(run.snapshot().memory.at(0x1000)[0] == 0x11);
    const auto pointer = run.snapshot().directory_replacement.next_way[0];
    released = run.apply(read(3, 0, 0x1140));
    CHECK(count(released, EventKind::PutM) == 1);
    CHECK(event(released, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(run.snapshot().directory_replacement.next_way[0] == pointer);
    const auto s = run.snapshot();
    CHECK(std::none_of(s.directory.begin(), s.directory.end(),
                      [](const DirectoryEntry& e) { return e.valid && e.base == 0x1000; }));
    CHECK(entry(run.snapshot(), 0x1100).mask == 1);

    RegionRun only(region_geometry(1, 3));
    only.apply(write(0, 0, 0x33, 0x1000));
    const auto next = only.apply(read(1, 0, 0x1040));
    CHECK(position(next, EventKind::ReleaseAck) < position(next, EventKind::GetS));
    CHECK(count(next, EventKind::GrantS) == 1 && count(next, EventKind::GrantM) == 0);
    CHECK(only.snapshot().directory_replacement.next_way[0] == 2); // Free did not reset or advance it.
    CHECK(!only.snapshot().directory[0].valid && only.snapshot().directory[1].base == 0x1000);
    CHECK(only.apply(read(2, 0, 0x1000)).read_bytes[0] == 0x33);
}

void region_inclusive_replacement() {
    RegionRun run(region_geometry(4, 1));
    run.apply(write(0, 0, 0x33, 0x10c0));
    run.apply(write(1, 0, 0x11, 0x1000));
    const auto replaced = run.apply(read(2, 1, 0x1140));
    const std::vector<std::uint64_t> lines{0x1000, 0x10c0};
    CHECK(addresses(replaced, EventKind::MemWrite) == lines);
    CHECK(addresses(replaced, EventKind::Invalidate) == lines);
    CHECK(event(replaced, EventKind::ProbeI).line == 0x1000);
    CHECK(event(replaced, EventKind::ProbeI).cause == Cause::DirectoryReplacement);
    CHECK(event(replaced, EventKind::DirectoryEvict).table == DirectoryTable::Region);
    CHECK(event(replaced, EventKind::MemRead).line == 0x1140);
    CHECK(position(replaced, EventKind::ProbeDone) < position(replaced, EventKind::MemRead));
    CHECK(entry(run.snapshot(), 0x1100).mask == 2);
    CHECK(run.apply(read(3, 0, 0x1000)).read_bytes[0] == 0x11);
}

void region_invariant_rejections() {
    RegionRun run;
    run.apply(read(0, 0, 0x1040));
    auto snapshot = run.snapshot();
    snapshot.directory[0].state = DirectoryState::U;
    snapshot.directory[0].mask = 0;
    snapshot.caches[0].slots[0] = CacheLine{};
    rejects<ModelError>([&] { validate_snapshot(run.config, snapshot); }, "region entry has no registered agents");
}

// The region buffer's tag table (docs/protocol.md, Region buffer). The
// invariant rejects a tag with more permission than its agent's registration.
// Under tree_plru a served miss or an in-place upgrade touches its tag, so the
// next install evicts the other tag; under round_robin, which has no touches,
// it evicts the older one.
void region_buffer_tags() {
    auto cfg = region_geometry(4, 4);
    cfg.owner_bypass_entries = cfg.owner_bypass_ways = 2;
    const auto tag = [](const ModelSnapshot& s, unsigned agent, std::uint64_t region) -> const BypassTag* {
        for (const auto& slot : s.bypass_tables.at(agent).slots)
            if (slot.valid && slot.base == region) return &slot;
        return nullptr;
    };
    RegionRun run(cfg);
    run.apply(read(0, 0, 0x1000));
    CHECK(tag(run.snapshot(), 0, 0x1000) && !tag(run.snapshot(), 0, 0x1000)->m);
    auto s = run.snapshot();
    s.bypass_tables[0].slots[0].m = true;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "region buffer M tag in a region that is not M");
    s = run.snapshot();
    s.bypass_tables[1].slots[0] = {true, 0x1000, false};
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "region buffer tag without its agent in the region's mask");
    s = run.snapshot();
    s.bypass_tables[0].slots[1] = {true, 0x1100, false};
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "region buffer tag without its agent in the region's mask");

    // Record 2 uses tag G: a read it serves, or a write whose GrantM upgrades
    // it in place, which also touches it.
    for (const bool upgrade : {false, true})
        for (const auto policy : {Replacement::TreePlru, Replacement::RoundRobin}) {
            cfg.replacement = policy;
            RegionRun tags(cfg);
            tags.apply(read(0, 0, 0x1000)); // Tag G.
            tags.apply(read(1, 0, 0x1100)); // Tag H.
            const auto use = tags.apply(upgrade ? write(2, 0, 1, 0x1040) : read(2, 0, 0x1040));
            CHECK(count(use, EventKind::BypassFill) == (upgrade ? 0u : 1u) && count(use, EventKind::GetM) == upgrade);
            CHECK(count(use, EventKind::BypassTableEvict) == 0 && tag(tags.snapshot(), 0, 0x1000)->m == upgrade);
            const auto install = tags.apply(read(3, 0, 0x1200)); // Tag K needs a way.
            const std::uint64_t evicted = policy == Replacement::TreePlru ? 0x1100 : 0x1000;
            CHECK(event(install, EventKind::BypassTableEvict).line == evicted);
            CHECK(!tag(tags.snapshot(), 0, evicted) && tag(tags.snapshot(), 0, 0x1200));
        }
}

// The sectored invariants catch what region-level checks cannot: per-line
// encodings, and a registration on one line while the agent holds another.
void sectored_invariant_rejections() {
    auto cfg = region_geometry();
    cfg.region_entry = RegionEntryFormat::Sectored;
    RegionRun run(cfg);
    run.apply(write(0, 0, 0x11));          // G0 M{CPU}
    run.apply(read(1, 1, 0x1040));         // G1 S{accel}
    const auto valid = run.snapshot();
    const auto& g = entry(valid);
    CHECK(g.state == DirectoryState::U && g.mask == 0 && g.lines.size() == 4);
    CHECK(g.lines[0].mask == 1 && g.lines[0].m && g.lines[1].mask == 2 && !g.lines[1].m && g.lines[2].mask == 0);
    const auto broken = [&](const std::string& message, const std::function<void(LineBits*)>& change) {
        auto s = valid;
        for (auto& slot : s.directory)
            if (slot.valid) change(slot.lines.data());
        rejects<ModelError>([&] { validate_snapshot(cfg, s); }, message);
    };
    broken("sectored M line needs one owner", [](LineBits* l) { l[0].mask = 3; });
    broken("sectored M line needs one owner", [](LineBits* l) { l[2].m = true; });
    broken("sectored entry tracks no line", [](LineBits* l) { l[0] = l[1] = LineBits{}; });
    broken("sectored line mask names nonexistent agent", [](LineBits* l) { l[2].mask = 4; });
    // The accel registered on G2 instead of the G1 it holds.
    broken("cached agent is not registered", [](LineBits* l) { std::swap(l[1], l[2]); });
    // A stale registration beside a held line: exact registration under notify.
    broken("registered agent does not hold the line", [](LineBits* l) { l[3].mask = 2; });
    broken("S copy is dirty or has incompatible permissions", [](LineBits* l) { l[1].m = true; });
    auto s = valid;
    for (auto& slot : s.directory) if (slot.valid) slot.mask = 1;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "sectored entry is not one mask and M bit per line");
    s = valid;
    for (auto& slot : s.directory) if (slot.valid) slot.lines.pop_back();
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "sectored entry is not one mask and M bit per line");
    // Line bits, even empty ones, belong only to a valid sectored entry.
    s = valid;
    for (auto& slot : s.directory) if (!slot.valid) slot.lines.resize(4);
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "invalid directory slot has permissions");
    RegionRun coarse;
    coarse.apply(write(0, 0, 0x11));
    s = coarse.snapshot();
    for (auto& slot : s.directory) if (slot.valid) slot.lines.resize(4);
    rejects<ModelError>([&] { validate_snapshot(coarse.config, s); }, "per-line bits outside a sectored entry");
    // The same stale bit is legal under silent, where registration only covers.
    cfg.clean_eviction = CleanEviction::Silent;
    s = valid;
    for (auto& slot : s.directory) if (slot.valid) slot.lines[3].mask = 2;
    validate_snapshot(cfg, s);
}

void region_single_line_units() {
    auto cfg = region_geometry(2, 2);
    cfg.region_lines = 1;
    RegionRun run(cfg);
    run.apply(write(0, 0, 0x11));
    run.apply(write(1, 0, 0x22, 0x1040));
    const auto shared = run.apply(read(2, 1, 0x1000));
    CHECK(count(shared, EventKind::Downgrade) == 1);
    CHECK(cached(run.snapshot(), 0, 0x1040).state == CacheState::M);
    CHECK(entry(run.snapshot(), 0x1040).state == DirectoryState::M);
}

Config dual_geometry(std::uint64_t cache = 4, std::uint64_t regions = 2) {
    auto cfg = region_geometry(cache, regions);
    cfg.mode = Mode::Dual;
    return cfg;
}
const RegionEntry& region(const ModelSnapshot& s, std::uint64_t base = 0x1000) {
    for (const auto& slot : s.dual_regions) if (slot.valid && slot.base == base) return slot;
    throw std::runtime_error("missing region entry");
}
bool no_line_entries(const ModelSnapshot& s) {
    return std::none_of(s.directory.begin(), s.directory.end(), [](const DirectoryEntry& e) { return e.valid; });
}

void dual_private_regions() {
    RegionRun run(dual_geometry());
    CHECK(run.snapshot().directory.size() == 4 && run.snapshot().dual_regions.size() == 2);
    for (const auto& slot : run.snapshot().dual_regions) CHECK(!slot.valid && slot.presence.size() == 4);
    const auto first = run.apply(read(0, 0, 0x1000));
    CHECK(count(first, EventKind::GrantM) == 1 && count(first, EventKind::GrantS) == 0);
    CHECK(event(first, EventKind::DirectoryAllocate).table == DirectoryTable::Region);
    CHECK(event(first, EventKind::DirectoryAllocate).line == 0x1000);
    CHECK(position(first, EventKind::DirectoryAllocate) < position(first, EventKind::MemRead));
    CHECK(position(first, EventKind::MemRead) < position(first, EventKind::GrantM));
    CHECK(position(first, EventKind::GrantM) < position(first, EventKind::Commit));
    CHECK(position(first, EventKind::Commit) < position(first, EventKind::CommitAck));
    CHECK(first.events.back().kind == EventKind::CommitAck && count(first, EventKind::Split) == 0);
    auto s = run.snapshot();
    CHECK(cached(s, 0).state == CacheState::M && !cached(s, 0).dirty);
    CHECK(region(s).owner == 0 && region(s).presence == std::vector<bool>({true, false, false, false}));
    CHECK(no_line_entries(s) && s.dual_region_replacement.next_way[0] == 1);
    const auto hit = run.apply(write(1, 0, 0x11));
    CHECK(hit.events.size() == 1 && hit.events[0].kind == EventKind::WriteHit);
    // The owner's miss on another line of its region sets that line's bit.
    const auto owner_miss = run.apply(read(2, 0, 0x1040));
    CHECK(count(owner_miss, EventKind::DirectoryAllocate) == 0 && count(owner_miss, EventKind::GrantM) == 1);
    CHECK(count(owner_miss, EventKind::ProbeS) == 0 && count(owner_miss, EventKind::ProbeI) == 0);
    s = run.snapshot();
    CHECK(region(s).presence == std::vector<bool>({true, true, false, false}));
    CHECK(cached(s, 0, 0x1040).state == CacheState::M && s.dual_region_replacement.next_way[0] == 1);
    run.apply(write(3, 1, 0x22, 0x1100));
    s = run.snapshot();
    CHECK(region(s, 0x1100).owner == 1 && s.dual_region_replacement.next_way[0] == 0 && no_line_entries(s));
    CHECK(run.apply(read(4, 0, 0x1000)).read_bytes[0] == 0x11);
}

void dual_release_rules() {
    RegionRun run(dual_geometry(2, 2));
    run.apply(write(0, 0, 0x11, 0x1000));
    run.apply(read(1, 0, 0x1040));
    auto released = run.apply(read(2, 0, 0x1080));
    CHECK(count(released, EventKind::PutM) == 1 && count(released, EventKind::DirectoryFree) == 0);
    CHECK(event(released, EventKind::DirtyWriteback).cause == Cause::CacheReplacement);
    CHECK(position(released, EventKind::MemAck) < position(released, EventKind::ReleaseAck));
    CHECK(position(released, EventKind::ReleaseAck) < position(released, EventKind::GetS));
    CHECK(run.snapshot().memory.at(0x1000)[0] == 0x11);
    CHECK(region(run.snapshot()).presence == std::vector<bool>({false, true, true, false}));
    released = run.apply(read(3, 0, 0x1100));
    CHECK(count(released, EventKind::PutS) == 1 && count(released, EventKind::DirectoryFree) == 0);
    CHECK(region(run.snapshot()).presence == std::vector<bool>({false, false, true, false}));
    const auto pointer = run.snapshot().dual_region_replacement.next_way[0];
    released = run.apply(read(4, 0, 0x1140)); // Releases 0x1080, the region's last present line.
    CHECK(event(released, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(event(released, EventKind::DirectoryFree).line == 0x1000);
    CHECK(position(released, EventKind::DirectoryFree) < position(released, EventKind::ReleaseAck));
    const auto s = run.snapshot();
    CHECK(s.dual_region_replacement.next_way[0] == pointer);
    CHECK(std::none_of(s.dual_regions.begin(), s.dual_regions.end(),
                       [](const RegionEntry& e) { return e.valid && e.base == 0x1000; }));
    CHECK(run.apply(read(5, 0, 0x1000)).read_bytes[0] == 0x11);
    CHECK(region(run.snapshot()).owner == 0);

    // The release frees the region before the demand allocates it again.
    RegionRun again(dual_geometry(1, 2));
    again.apply(write(0, 0, 0x44, 0x1000));
    const auto refill = again.apply(read(1, 0, 0x1040));
    CHECK(count(refill, EventKind::PutM) == 1 && count(refill, EventKind::DirectoryEvict) == 0);
    CHECK(event(refill, EventKind::DirectoryFree).line == 0x1000);
    CHECK(event(refill, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(event(refill, EventKind::DirectoryAllocate).line == 0x1000);
    CHECK(event(refill, EventKind::DirectoryAllocate).table == DirectoryTable::Region);
    CHECK(position(refill, EventKind::DirectoryFree) < position(refill, EventKind::ReleaseAck));
    CHECK(position(refill, EventKind::ReleaseAck) < position(refill, EventKind::GetS));
    CHECK(position(refill, EventKind::GetS) < position(refill, EventKind::DirectoryAllocate));
    const auto refilled = again.snapshot();
    CHECK(!refilled.dual_regions[0].valid && refilled.dual_region_replacement.next_way[0] == 0);
    CHECK(refilled.dual_regions[1].valid && refilled.dual_regions[1].base == 0x1000);
    CHECK(refilled.dual_regions[1].presence == std::vector<bool>({false, true, false, false}));
    CHECK(again.apply(read(2, 0, 0x1000)).read_bytes[0] == 0x44);
}

// Line entries in dual mode are released by the line rule.
void dual_line_entry_releases() {
    RegionRun run(dual_geometry(2, 2));
    run.apply(write(0, 0, 0x11, 0x1000));
    run.apply(write(1, 0, 0x12, 0x1040));
    run.apply(read(2, 1, 0x1000)); // Split: S, {0, 1}.
    auto released = run.apply(read(3, 0, 0x1100)); // Releases agent 0's S copy of 0x1000.
    CHECK(count(released, EventKind::PutS) == 1 && count(released, EventKind::DirectoryFree) == 0);
    CHECK(count(released, EventKind::MemWrite) == 0);
    auto s = run.snapshot();
    CHECK(entry(s).state == DirectoryState::S && entry(s).mask == 2);
    CHECK(region(s).presence == std::vector<bool>({false, true, false, false}));
    CHECK(region(s, 0x1100).owner == 0);
    run.apply(read(4, 1, 0x1080));
    released = run.apply(read(5, 1, 0x10c0)); // Releases agent 1's copy of 0x1000, its last holder.
    CHECK(count(released, EventKind::PutS) == 1 && count(released, EventKind::Split) == 1);
    CHECK(event(released, EventKind::DirectoryFree).table == DirectoryTable::Line);
    CHECK(event(released, EventKind::DirectoryFree).line == 0x1000);
    CHECK(position(released, EventKind::DirectoryFree) < position(released, EventKind::ReleaseAck));
    s = run.snapshot();
    CHECK(std::none_of(s.directory.begin(), s.directory.end(),
                       [](const DirectoryEntry& e) { return e.valid && e.base == 0x1000; }));
    // No merging: the owner's next miss sets the line's presence bit again.
    // Releasing its dirty 0x1040 first frees the region, so it is reallocated.
    const auto owner = run.apply(read(6, 0, 0x1000));
    CHECK(owner.read_bytes[0] == 0x11 && count(owner, EventKind::Split) == 0);
    CHECK(count(owner, EventKind::GrantM) == 1 && count(owner, EventKind::PutM) == 1);
    CHECK(region(run.snapshot()).owner == 0);
    CHECK(region(run.snapshot()).presence == std::vector<bool>({true, false, false, false}));
}

void dual_region_replacement() {
    RegionRun run(dual_geometry(4, 1));
    run.apply(write(0, 0, 0x33, 0x10c0));
    run.apply(write(1, 0, 0x11, 0x1000)); // Slot order differs from address order.
    const auto replaced = run.apply(read(2, 1, 0x1100));
    // One line-scope probe per present line, never a region probe or absent lines.
    const std::vector<std::uint64_t> lines{0x1000, 0x10c0};
    CHECK(addresses(replaced, EventKind::ProbeI) == lines);
    CHECK(addresses(replaced, EventKind::ProbeDone) == lines);
    CHECK(addresses(replaced, EventKind::MemWrite) == lines);
    CHECK(addresses(replaced, EventKind::Invalidate) == lines);
    for (const auto& e : replaced.events) {
        if (e.kind == EventKind::ProbeI) CHECK(e.agent == 0 && e.cause == Cause::DirectoryReplacement);
        if (e.kind == EventKind::Invalidate || e.kind == EventKind::DirtyWriteback)
            CHECK(e.agent == 0 && e.cause == Cause::DirectoryReplacement);
    }
    CHECK(count(replaced, EventKind::DirtyWriteback) == 2 && count(replaced, EventKind::Split) == 0);
    CHECK(event(replaced, EventKind::DirectoryEvict).line == 0x1000);
    CHECK(event(replaced, EventKind::DirectoryEvict).table == DirectoryTable::Region);
    CHECK(event(replaced, EventKind::DirectoryAllocate).line == 0x1100);
    CHECK(position(replaced, EventKind::ProbeDone) < position(replaced, EventKind::DirectoryEvict));
    CHECK(position(replaced, EventKind::DirectoryEvict) < position(replaced, EventKind::DirectoryAllocate));
    CHECK(position(replaced, EventKind::DirectoryAllocate) < position(replaced, EventKind::MemRead));
    CHECK(count(replaced, EventKind::GrantM) == 1);
    const auto s = run.snapshot();
    CHECK(region(s, 0x1100).owner == 1 && no_line_entries(s));
    CHECK(s.caches[0].slots[0].state == CacheState::I && s.caches[0].slots[1].state == CacheState::I);
    CHECK(run.apply(read(3, 0, 0x1000)).read_bytes[0] == 0x11);

    // The victim may be the requester's own region.
    RegionRun self(dual_geometry(2, 1));
    self.apply(write(0, 0, 0x44, 0x1000));
    const auto own = self.apply(read(1, 0, 0x1100));
    CHECK(addresses(own, EventKind::ProbeI) == std::vector<std::uint64_t>{0x1000});
    CHECK(event(own, EventKind::ProbeI).agent == 0 && count(own, EventKind::PutM) == 0);
    CHECK(addresses(own, EventKind::MemWrite) == std::vector<std::uint64_t>{0x1000});
    CHECK(position(own, EventKind::DirectoryEvict) < position(own, EventKind::DirectoryAllocate));
    // With one cache line, the release empties the region first, so nothing is evicted.
    RegionRun freed(dual_geometry(1, 1));
    freed.apply(write(0, 0, 0x44, 0x1000));
    const auto refill = freed.apply(read(1, 0, 0x1100));
    CHECK(count(refill, EventKind::PutM) == 1 && count(refill, EventKind::DirectoryEvict) == 0);
    CHECK(position(refill, EventKind::DirectoryFree) < position(refill, EventKind::DirectoryAllocate));
    CHECK(count(refill, EventKind::ProbeI) == 0);
}

// Split events follow Commit, after the line transition's grant.
void check_split_order(const StepResult& r, EventKind grant) {
    CHECK(count(r, EventKind::Split) == 1);
    CHECK(event(r, EventKind::DirectoryAllocate).table == DirectoryTable::Line);
    CHECK(position(r, EventKind::DirectoryAllocate) < position(r, EventKind::MemRead));
    CHECK(position(r, EventKind::MemRead) < position(r, grant));
    CHECK(position(r, grant) < position(r, EventKind::Commit));
    CHECK(position(r, EventKind::Commit) < position(r, EventKind::Split));
    CHECK(r.events.back().kind == EventKind::CommitAck);
}

void dual_present_splits() {
    for (const bool writing : {false, true}) {
        RegionRun run(dual_geometry());
        run.apply(write(0, 0, 0x11, 0x1000));
        run.apply(write(1, 0, 0x22, 0x1040));
        const auto split = run.apply(writing ? write(2, 1, 0x33, 0x1000) : read(2, 1, 0x1000));
        check_split_order(split, writing ? EventKind::GrantM : EventKind::GrantS);
        // The transferred line is "M, b != a": a line-scope probe of the target only.
        const auto probe = writing ? EventKind::ProbeI : EventKind::ProbeS;
        CHECK(addresses(split, probe) == std::vector<std::uint64_t>{0x1000});
        CHECK(count(split, writing ? EventKind::ProbeS : EventKind::ProbeI) == 0);
        CHECK(event(split, probe).agent == 0 && event(split, probe).cause == Cause::Coherence);
        CHECK(addresses(split, EventKind::MemWrite) == std::vector<std::uint64_t>{0x1000});
        CHECK(event(split, EventKind::DirtyWriteback).cause == Cause::Coherence);
        CHECK(addresses(split, writing ? EventKind::Invalidate : EventKind::Downgrade) ==
              std::vector<std::uint64_t>{0x1000});
        CHECK(position(split, EventKind::ProbeDone) < position(split, EventKind::MemRead));
        CHECK(event(split, EventKind::PresenceTransfer).agent == 0);
        CHECK(position(split, EventKind::Split) < position(split, EventKind::PresenceTransfer));
        CHECK(count(split, EventKind::DirectoryFree) == 0);
        auto s = run.snapshot();
        CHECK(entry(s).state == (writing ? DirectoryState::M : DirectoryState::S));
        CHECK(entry(s).mask == (writing ? 2u : 3u));
        CHECK(region(s).owner == 0 && region(s).presence == std::vector<bool>({false, true, false, false}));
        CHECK(cached(s, 0, 0x1040).state == CacheState::M && cached(s, 0, 0x1040).dirty);
        CHECK(s.memory.at(0x1000)[0] == 0x11);
        if (!writing) {
            CHECK(split.read_bytes[0] == 0x11);
            CHECK(cached(s, 0).state == CacheState::S && !cached(s, 0).dirty);
            // Line-entry precedence: the owner's upgrade is a line transition.
            const auto upgrade = run.apply(write(3, 0, 0x44, 0x1000));
            CHECK(count(upgrade, EventKind::PermissionMiss) == 1);
            CHECK(addresses(upgrade, EventKind::ProbeI) == std::vector<std::uint64_t>{0x1000});
            CHECK(event(upgrade, EventKind::ProbeI).agent == 1);
            CHECK(count(upgrade, EventKind::Split) == 0 && count(upgrade, EventKind::DirectoryAllocate) == 0);
            s = run.snapshot();
            CHECK(entry(s).state == DirectoryState::M && entry(s).mask == 1);
        } else {
            // Line-entry precedence: the owner's miss on its own region's line.
            const auto owner = run.apply(read(3, 0, 0x1000));
            CHECK(owner.read_bytes[0] == 0x33 && count(owner, EventKind::GrantS) == 1);
            CHECK(addresses(owner, EventKind::ProbeS) == std::vector<std::uint64_t>{0x1000});
            CHECK(event(owner, EventKind::ProbeS).agent == 1);
            CHECK(count(owner, EventKind::Split) == 0 && count(owner, EventKind::DirectoryAllocate) == 0);
            s = run.snapshot();
            CHECK(entry(s).state == DirectoryState::S && entry(s).mask == 3);
        }
        CHECK(region(s).presence == std::vector<bool>({false, true, false, false}));
    }
}

void dual_absent_splits() {
    RegionRun run(dual_geometry());
    run.apply(write(0, 0, 0x11, 0x1000));
    const auto reading = run.apply(read(1, 1, 0x1040));
    check_split_order(reading, EventKind::GrantS);
    CHECK(count(reading, EventKind::ProbeS) == 0 && count(reading, EventKind::ProbeI) == 0);
    CHECK(count(reading, EventKind::PresenceTransfer) == 0 && count(reading, EventKind::DirectoryFree) == 0);
    CHECK(event(reading, EventKind::DirectoryAllocate).line == 0x1040);
    CHECK(reading.read_bytes == Bytes(8, 0));
    const auto writing = run.apply(write(2, 1, 0x22, 0x1080));
    check_split_order(writing, EventKind::GrantM);
    CHECK(count(writing, EventKind::ProbeS) == 0 && count(writing, EventKind::ProbeI) == 0);
    CHECK(count(writing, EventKind::PresenceTransfer) == 0);
    CHECK(count(run.apply(write(3, 1, 0x23, 0x1080)), EventKind::WriteHit) == 1);
    const auto s = run.snapshot();
    CHECK(entry(s, 0x1040).state == DirectoryState::S && entry(s, 0x1040).mask == 2);
    CHECK(entry(s, 0x1080).state == DirectoryState::M && entry(s, 0x1080).mask == 2);
    CHECK(region(s).owner == 0 && region(s).presence == std::vector<bool>({true, false, false, false}));
    CHECK(cached(s, 0).state == CacheState::M && cached(s, 0).dirty);
}

void dual_split_frees_region() {
    RegionRun run(dual_geometry());
    run.apply(write(0, 0, 0x11, 0x1000));
    const auto split = run.apply(write(1, 1, 0x22, 0x1000));
    check_split_order(split, EventKind::GrantM);
    CHECK(event(split, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(event(split, EventKind::DirectoryFree).line == 0x1000);
    CHECK(position(split, EventKind::PresenceTransfer) < position(split, EventKind::DirectoryFree));
    CHECK(position(split, EventKind::DirectoryFree) < position(split, EventKind::CommitAck));
    auto s = run.snapshot();
    CHECK(std::none_of(s.dual_regions.begin(), s.dual_regions.end(), [](const RegionEntry& e) { return e.valid; }));
    CHECK(s.dual_region_replacement.next_way[0] == 1 && entry(s).mask == 2);
    // A new region entry for the same region coexists with the line entry.
    const auto owner = run.apply(read(2, 0, 0x1040));
    CHECK(event(owner, EventKind::DirectoryAllocate).table == DirectoryTable::Region);
    CHECK(count(owner, EventKind::Split) == 0 && count(owner, EventKind::GrantM) == 1);
    s = run.snapshot();
    CHECK(region(s).owner == 0 && region(s).presence == std::vector<bool>({false, true, false, false}));
    CHECK(entry(s).state == DirectoryState::M && entry(s).mask == 2);

    // With one line per region every split transfers the only presence bit.
    auto cfg = dual_geometry();
    cfg.region_lines = 1;
    RegionRun single(cfg);
    CHECK(single.snapshot().dual_regions[0].presence.size() == 1);
    single.apply(write(0, 0, 0x11, 0x1000));
    const auto shared = single.apply(read(1, 1, 0x1000));
    check_split_order(shared, EventKind::GrantS);
    CHECK(count(shared, EventKind::PresenceTransfer) == 1 && count(shared, EventKind::DirtyWriteback) == 1);
    CHECK(event(shared, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(shared.read_bytes[0] == 0x11);
    const auto upgrade = single.apply(write(2, 0, 0x22, 0x1000));
    CHECK(count(upgrade, EventKind::PermissionMiss) == 1 && count(upgrade, EventKind::ProbeI) == 1);
    CHECK(count(upgrade, EventKind::DirectoryAllocate) == 0 && count(upgrade, EventKind::Split) == 0);
    const auto other = single.apply(read(3, 1, 0x1040));
    CHECK(count(other, EventKind::GrantM) == 1 && count(other, EventKind::Split) == 0);
    s = single.snapshot();
    CHECK(region(s, 0x1040).owner == 1 && region(s, 0x1040).presence == std::vector<bool>({true}));
    CHECK(entry(s).state == DirectoryState::M && entry(s).mask == 1);
    CHECK(std::none_of(s.dual_regions.begin(), s.dual_regions.end(),
                       [](const RegionEntry& e) { return e.valid && e.base == 0x1000; }));
}

// The line-table victim is a line of another region; its probes and writebacks
// are split replacements, and its region's presence bits are untouched.
void dual_split_victim() {
    auto cfg = dual_geometry();
    cfg.directory_line_entries = cfg.directory_line_ways = 1;
    RegionRun run(cfg);
    run.apply(write(0, 0, 0x11, 0x1000));
    run.apply(write(1, 0, 0x12, 0x1040));
    run.apply(write(2, 1, 0x22, 0x1100));
    run.apply(write(3, 1, 0x23, 0x1000)); // Split of 0x1000: M, {1}.
    const auto split = run.apply(read(4, 0, 0x1140)); // Absent split of agent 1's region.
    check_split_order(split, EventKind::GrantS);
    CHECK(count(split, EventKind::PresenceTransfer) == 0);
    CHECK(addresses(split, EventKind::ProbeI) == std::vector<std::uint64_t>{0x1000});
    CHECK(event(split, EventKind::ProbeI).agent == 1);
    std::size_t victim_events = 0;
    for (const auto& e : split.events)
        if (e.line == 0x1000) {
            ++victim_events;
            CHECK(e.cause == Cause::SplitReplacement && e.target_line == 0x1140);
        }
    CHECK(victim_events == 8); // ProbeI, ProbeData, DirtyWriteback, MemWrite, MemAck, Invalidate, ProbeDone, Evict.
    CHECK(event(split, EventKind::DirtyWriteback).cause == Cause::SplitReplacement);
    CHECK(event(split, EventKind::Invalidate).cause == Cause::SplitReplacement);
    CHECK(event(split, EventKind::DirectoryEvict).table == DirectoryTable::Line);
    CHECK(event(split, EventKind::DirectoryAllocate).cause == Cause::Coherence);
    CHECK(position(split, EventKind::ProbeDone) < position(split, EventKind::DirectoryEvict));
    CHECK(position(split, EventKind::DirectoryEvict) < position(split, EventKind::DirectoryAllocate));
    auto s = run.snapshot();
    CHECK(s.memory.at(0x1000)[0] == 0x23);
    CHECK(entry(s, 0x1140).state == DirectoryState::S && entry(s, 0x1140).mask == 1);
    CHECK(region(s).presence == std::vector<bool>({false, true, false, false}));
    CHECK(region(s, 0x1100).presence == std::vector<bool>({true, false, false, false}));
    // The evicted line is untracked, so the owner's miss sets its presence bit.
    const auto owner = run.apply(read(5, 0, 0x1000));
    CHECK(owner.read_bytes[0] == 0x23 && count(owner, EventKind::GrantM) == 1);
    CHECK(count(owner, EventKind::DirectoryAllocate) == 0 && count(owner, EventKind::Split) == 0);
    CHECK(region(run.snapshot()).presence == std::vector<bool>({true, true, false, false}));
}

// Region replacement probes only present lines; line entries of the region,
// and their holders' copies, survive.
void dual_replacement_keeps_line_entries() {
    RegionRun run(dual_geometry(4, 1));
    run.apply(write(0, 0, 0x11, 0x1000));
    run.apply(read(1, 0, 0x1040)); // Present and clean.
    run.apply(read(2, 1, 0x1080));
    run.apply(write(3, 1, 0x33, 0x1000));
    const auto replaced = run.apply(read(4, 1, 0x1100));
    CHECK(addresses(replaced, EventKind::ProbeI) == std::vector<std::uint64_t>{0x1040});
    CHECK(addresses(replaced, EventKind::Invalidate) == std::vector<std::uint64_t>{0x1040});
    CHECK(event(replaced, EventKind::Invalidate).agent == 0);
    CHECK(event(replaced, EventKind::Invalidate).cause == Cause::DirectoryReplacement);
    CHECK(count(replaced, EventKind::ProbeData) == 0 && count(replaced, EventKind::MemWrite) == 0);
    CHECK(count(replaced, EventKind::DirtyWriteback) == 0 && count(replaced, EventKind::Split) == 0);
    CHECK(event(replaced, EventKind::DirectoryEvict).table == DirectoryTable::Region);
    CHECK(event(replaced, EventKind::DirectoryEvict).line == 0x1000);
    auto s = run.snapshot();
    CHECK(region(s, 0x1100).owner == 1);
    CHECK(entry(s).state == DirectoryState::M && entry(s).mask == 2);
    CHECK(entry(s, 0x1080).state == DirectoryState::S && entry(s, 0x1080).mask == 2);
    CHECK(cached(s, 1).dirty && cached(s, 1, 0x1080).state == CacheState::S);
    const auto owner = run.apply(read(5, 0, 0x1000)); // A line transition; no region is allocated.
    CHECK(owner.read_bytes[0] == 0x33 && count(owner, EventKind::DirectoryAllocate) == 0);
    CHECK(addresses(owner, EventKind::ProbeS) == std::vector<std::uint64_t>{0x1000});
    s = run.snapshot();
    CHECK(entry(s).state == DirectoryState::S && entry(s).mask == 3);
    CHECK(std::none_of(s.dual_regions.begin(), s.dual_regions.end(),
                       [](const RegionEntry& e) { return e.valid && e.base == 0x1000; }));
}

void dual_invariant_rejections() {
    RegionRun run(dual_geometry());
    run.apply(write(0, 0, 0x11, 0x1000));
    run.apply(read(1, 0, 0x1040));
    const auto valid = run.snapshot();
    const auto broken = [&](const std::function<void(ModelSnapshot&)>& change, const std::string& text) {
        auto s = valid;
        change(s);
        rejects<ModelError>([&] { validate_snapshot(run.config, s); }, text);
    };
    const auto& cfg = run.config;
    const auto at = [&](ModelSnapshot& s) -> RegionEntry& {
        for (auto& slot : s.dual_regions) if (slot.valid) return slot;
        throw std::runtime_error("missing region entry");
    };
    broken([&](auto& s) { at(s).presence[0] = false; }, "cache line has no directory coverage");
    broken([&](auto& s) { at(s).presence[2] = true; }, "present line is not held by its owner");
    broken([&](auto& s) { at(s).owner = 1; }, "cache line has no directory coverage");
    broken([&](auto& s) { at(s).owner = 2; }, "region owner names nonexistent agent");
    broken([&](auto& s) { at(s).presence.resize(3); }, "one bit per line");
    broken([&](auto& s) { at(s).base = 0x1040; }, "aligned region");
    broken([&](auto& s) { s.dual_regions[1] = at(s); }, "duplicate region tag");
    broken([](auto& s) { s.dual_regions[1] = {true, 0x2000, 0, std::vector<bool>(4)}; }, "no present lines");
    broken([](auto& s) { s.dual_regions[1].presence[0] = true; }, "invalid region slot has presence bits");
    broken([](auto& s) { s.dual_region_replacement.next_way[0] = 2; }, "region table pointer out of bounds");
    broken([](auto& s) { s.dual_regions.pop_back(); }, "region table capacity mismatch");
    broken([&](auto& s) {
        for (auto& slot : s.caches[0].slots) if (slot.line == 0x1040) slot.state = CacheState::S;
    }, "present line is not M");
    // A region entry and a line entry for another line of its region coexist,
    // but one line is never tracked by both.
    auto coexist = valid;
    at(coexist).presence[1] = false;
    coexist.directory[0] = {true, 0x1040, DirectoryState::M, 1, {}};
    validate_snapshot(cfg, coexist);
    at(coexist).presence[1] = true;
    rejects<ModelError>([&] { validate_snapshot(cfg, coexist); }, "both a line entry and a presence bit");
    rejects<ModelError>([&] { validate_snapshot(geometry(4), valid); }, "region table outside dual mode");
}

// docs/protocol.md, Variant invariants. Each broken snapshot sits beside the
// nearest one that validates, so only the named rule can reject it.
void dual_variant_invariant_rejections() {
    const auto at = [](ModelSnapshot& s, std::uint64_t base) -> RegionEntry& {
        for (auto& slot : s.dual_regions) if (slot.valid && slot.base == base) return slot;
        throw std::runtime_error("missing region entry");
    };
    const auto slot_of = [](ModelSnapshot& s, unsigned agent, std::uint64_t line) -> CacheLine& {
        for (auto& slot : s.caches.at(agent).slots) if (slot.state != CacheState::I && slot.line == line) return slot;
        throw std::runtime_error("missing cache line");
    };
    // Merge without the bypass: the CPU owns G with G0 (dirty) and G1 present.
    auto merge = dual_geometry();
    merge.dual_merge = DualMerge::Lazy;
    RegionRun merged(merge);
    merged.apply(write(0, 0, 0x11, 0x1000));
    merged.apply(read(1, 0, 0x1040));
    auto s = merged.snapshot();
    // A set bit may cover the owner's S copy, which is clean like any S copy.
    slot_of(s, 0, 0x1040).state = CacheState::S;
    validate_snapshot(merge, s);
    slot_of(s, 0, 0x1040).dirty = true;
    rejects<ModelError>([&] { validate_snapshot(merge, s); }, "S copy under a presence bit is dirty");
    // Without the bypass a set bit stays exact under notify, merge or not.
    s = merged.snapshot();
    at(s, 0x1000).presence[2] = true;
    rejects<ModelError>([&] { validate_snapshot(merge, s); }, "present line is not held by its owner");

    // The bypass: the CPU's read of G0 is granted, and its read of G1 is a
    // bypass fill, an unseen line with its bit clear.
    auto both = merge;
    both.owner_bypass_entries = both.owner_bypass_ways = 2;
    auto bypass_only = both;
    bypass_only.dual_merge = DualMerge::None;
    RegionRun granted(both);
    granted.apply(read(0, 0, 0x1000));
    granted.apply(read(1, 0, 0x1040));
    s = granted.snapshot();
    CHECK(at(s, 0x1000).bypass == BypassState::Granted && !at(s, 0x1000).presence[1]);
    CHECK(slot_of(s, 0, 0x1040).state == CacheState::M);
    validate_snapshot(bypass_only, s);
    // An unseen line is M even with merge on: only a set bit covers an S copy.
    slot_of(s, 0, 0x1040).state = CacheState::S;
    rejects<ModelError>([&] { validate_snapshot(both, s); }, "present line is not M");
    // A set bit whose owner holds nothing: exact with the bypass alone; only a
    // merge with the bypass can leave a split's stale registration in a bit.
    s = granted.snapshot();
    at(s, 0x1000).presence[2] = true;
    rejects<ModelError>([&] { validate_snapshot(bypass_only, s); }, "present line is not held by its owner");
    validate_snapshot(both, s);

    // An 8-slot pool of 2 ways, so 4 sets: G (region number 16) and line
    // 0x2000 (line number 128) both select set 0, slots 0 and 1.
    auto pool = dual_geometry();
    pool.dual_pool_entries = 8;
    pool.dual_pool_ways = 2;
    RegionRun pooled(pool);
    pooled.apply(read(0, 0, 0x1000));
    const auto valid = pooled.snapshot();
    CHECK(valid.dual_regions[0].valid && valid.dual_regions[0].base == 0x1000);
    const DirectoryEntry line_entry{true, 0x2000, DirectoryState::U, 0, {}};
    s = valid;
    s.directory[1] = line_entry;
    validate_snapshot(pool, s);
    s = valid;
    s.directory[0] = line_entry;
    rejects<ModelError>([&] { validate_snapshot(pool, s); }, "pool slot holds two entries");
    s = valid;
    s.directory[2] = line_entry;
    rejects<ModelError>([&] { validate_snapshot(pool, s); }, "directory entry is in the wrong set");
    s = valid;
    s.dual_regions[2] = s.dual_regions[0];
    s.dual_regions[0] = RegionEntry{false, 0, 0, std::vector<bool>(4)};
    rejects<ModelError>([&] { validate_snapshot(pool, s); }, "region entry is in the wrong set");
}

// docs/protocol.md, Filter invariants, and the recently-split filter's state.
// Each broken snapshot sits beside one that validates. In each run the CPU's
// read of G0 is granted, and its read of G1 is a bypass fill (an unseen line).
void probe_filter_invariant_rejections() {
    auto bypass = dual_geometry();
    bypass.owner_bypass_entries = bypass.owner_bypass_ways = 2;
    const auto granted = [](const Config& cfg) {
        RegionRun run(cfg);
        run.apply(read(0, 0, 0x1000));
        run.apply(read(1, 0, 0x1040));
        return run.snapshot();
    };
    const auto revoke = [](ModelSnapshot s) {
        for (auto& slot : s.dual_regions) if (slot.valid) slot.bypass = BypassState::Revoked;
        for (auto& tag : s.bypass_tables[0].slots) tag.valid = false;
        return s;
    };
    // The resync: no entry is ever revoked.
    auto resync = bypass;
    resync.bypass_resync = BypassResync::HeldMask;
    auto s = revoke(granted(resync));
    validate_snapshot(bypass, s);
    rejects<ModelError>([&] { validate_snapshot(resync, s); }, "revoked region entry with the resync");

    // The bypassed-line filter: the CPU's filter holds G1's bits. Extra bits in the
    // filter of an agent that owns a granted or revoked entry are legal; any bit
    // in the filter of an agent that owns neither is not.
    auto line_filter = bypass;
    line_filter.bypass_filter_bits = 8;
    const auto filled = granted(line_filter);
    s = filled;
    s.bypass_filters[0].assign(8, true);
    validate_snapshot(line_filter, s);
    s.bypass_filters[1][3] = true;
    rejects<ModelError>([&] { validate_snapshot(line_filter, s); },
                        "bypassed-line filter not cleared with no granted or revoked entry");
    validate_snapshot(line_filter, revoke(filled));
    s = filled;
    s.bypass_filters[0].assign(8, false);
    rejects<ModelError>([&] { validate_snapshot(line_filter, s); },
                        "unseen line is absent from its owner's bypassed-line filter");

    // The recently-split filter: one demand Commit (the bypass fill has none),
    // so the count is 1 of period 2.
    auto split = bypass;
    split.split_filter_bits = 8;
    split.split_filter_period = 2;
    const auto counted = granted(split);
    CHECK(counted.split_filter.size() == 8 && counted.split_filter_commits == 1);
    s = counted;
    s.split_filter.resize(4);
    rejects<ModelError>([&] { validate_snapshot(split, s); }, "recently-split filter size mismatch");
    s = counted;
    s.split_filter_commits = 2;
    rejects<ModelError>([&] { validate_snapshot(split, s); }, "recently-split filter count reached its period");
    s.split_filter_commits = 0;
    validate_snapshot(split, s);
    rejects<ModelError>([&] { validate_snapshot(bypass, counted); }, "recently-split filter with the filter off");
    s = granted(bypass);
    validate_snapshot(bypass, s);
    s.split_filter_commits = 1;
    rejects<ModelError>([&] { validate_snapshot(bypass, s); }, "recently-split filter with the filter off");
}

// docs/protocol.md, Non-inclusive invariants. One line entry and 4 counters of 2
// bits: C and A read 0x1000 (counter 0), then A's read of 0x1040 (counter 1)
// hides 0x1000's entry, so both copies are hidden and counter 0 is 2.
void non_inclusive_invariant_rejections() {
    auto cfg = geometry(2, 1);
    cfg.hidden_filter_buckets = 4;
    cfg.hidden_filter_counter_bits = 2;
    CoherenceModel model(cfg);
    model.apply(read(0, 0));
    model.apply(read(1, 1));
    const auto shared = model.snapshot();
    model.apply(read(2, 1, 0x1040));
    const auto hidden = model.snapshot();
    CHECK((hidden.hidden_counters == std::vector<std::uint32_t>{2, 0, 0, 0}));
    const auto slot_of = [](ModelSnapshot& s, unsigned agent, std::uint64_t line) -> CacheLine& {
        for (auto& slot : s.caches.at(agent).slots) if (slot.state != CacheState::I && slot.line == line) return slot;
        throw std::runtime_error("missing cache line");
    };
    // A hide by hand is legal; dropping the entry without counting its copies is not.
    auto s = shared;
    s.directory[0] = DirectoryEntry{};
    s.hidden_counters[0] = 2;
    validate_snapshot(cfg, s);
    s.hidden_counters[0] = 1;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "hidden counter differs from its hidden copies");
    s.hidden_counters[0] = 3;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "hidden counter differs from its hidden copies");
    s = hidden;
    s.hidden_counters.push_back(0);
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "hidden counter count mismatch");
    // A counter equal to its hidden copies must still fit its bits.
    auto one_bit = cfg;
    one_bit.hidden_filter_counter_bits = 1;
    rejects<ModelError>([&] { validate_snapshot(one_bit, hidden); }, "hidden counter above its maximum");
    // N2: a hidden copy is clean S. A dirty S copy breaks no other check.
    s = hidden;
    slot_of(s, 1, 0x1000).dirty = true;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "hidden copy is not clean S");
    s = hidden;
    slot_of(s, 1, 0x1000).state = CacheState::M;
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "hidden copy is not clean S");

    // N4, dual mode with lazy merge: the CPU owns G with G1 present in S (clean,
    // as a merge leaves it). An accelerator copy of G1 counted as hidden is a
    // missed holder, and with the owner's copy clean S nothing else fails.
    auto merge = dual_geometry();
    merge.dual_merge = DualMerge::Lazy;
    merge.hidden_filter_buckets = 4;
    RegionRun merged(merge);
    merged.apply(write(0, 0, 0x11, 0x1000));
    merged.apply(read(1, 0, 0x1040));
    s = merged.snapshot();
    slot_of(s, 0, 0x1040).state = CacheState::S;
    validate_snapshot(merge, s);
    s.caches[1].slots[0] = slot_of(s, 0, 0x1040);
    ++s.hidden_counters[1];
    rejects<ModelError>([&] { validate_snapshot(merge, s); }, "hidden copy of a line with a set presence bit");
}

Config exclusive(Config cfg) {
    cfg.read_grant = ReadGrant::Exclusive;
    return cfg;
}

void exclusive_line_grants() {
    {   // A private read then write needs no second request.
        CoherenceModel model(exclusive(geometry()));
        const auto first = model.apply(read(0, 0));
        CHECK(count(first, EventKind::GrantM) == 1 && count(first, EventKind::GrantS) == 0);
        CHECK(entry(model.snapshot()).state == DirectoryState::M && entry(model.snapshot()).mask == 1);
        CHECK(cached(model.snapshot(), 0).state == CacheState::M && !cached(model.snapshot(), 0).dirty);
        const auto store = model.apply(write(1, 0, 0x1122334455667788ULL));
        CHECK(store.events.size() == 1 && store.events[0].kind == EventKind::WriteHit);
        CHECK(cached(model.snapshot(), 0).dirty);
    }
    {   // The other agent's read probes the clean M copy: one ProbeS, no writeback.
        CoherenceModel model(exclusive(geometry()));
        model.apply(read(0, 0));
        const auto shared = model.apply(read(1, 1));
        CHECK(count(shared, EventKind::ProbeS) == 1 && count(shared, EventKind::ProbeData) == 0);
        CHECK(count(shared, EventKind::MemWrite) == 0 && count(shared, EventKind::Downgrade) == 1);
        CHECK(count(shared, EventKind::GrantS) == 1 && count(shared, EventKind::GrantM) == 0);
        const auto s = model.snapshot();
        CHECK(entry(s).state == DirectoryState::S && entry(s).mask == 3);
        CHECK(cached(s, 0).state == CacheState::S && cached(s, 1).state == CacheState::S);
    }
    {   // The other agent's write invalidates it: one ProbeI, no writeback.
        CoherenceModel model(exclusive(geometry()));
        model.apply(read(0, 0));
        const auto writer = model.apply(write(1, 1, 0x11));
        CHECK(count(writer, EventKind::ProbeI) == 1 && count(writer, EventKind::ProbeData) == 0);
        CHECK(count(writer, EventKind::MemWrite) == 0 && count(writer, EventKind::Invalidate) == 1);
        CHECK(entry(model.snapshot()).state == DirectoryState::M && entry(model.snapshot()).mask == 2);
    }
    {   // After a store the copy is dirty: the other agent's read costs one writeback.
        CoherenceModel model(exclusive(geometry()));
        model.apply(read(0, 0));
        model.apply(write(1, 0, 0x1122334455667788ULL));
        const auto shared = model.apply(read(2, 1));
        CHECK(shared.read_bytes == first_value);
        CHECK(count(shared, EventKind::ProbeS) == 1 && count(shared, EventKind::ProbeData) == 1);
        CHECK(count(shared, EventKind::MemWrite) == 1 && entry(model.snapshot()).mask == 3);
    }
    {   // Only U and absent entries change: a reader of an S entry still gets GrantS.
        CoherenceModel model(exclusive(geometry()));
        model.apply(read(0, 0));
        model.apply(read(1, 1));
        const auto fresh = model.apply(read(2, 1, 0x1040));
        CHECK(count(fresh, EventKind::GrantM) == 1);
        const auto shared = model.apply(read(3, 0, 0x1040));
        CHECK(count(shared, EventKind::GrantS) == 1 && count(shared, EventKind::ProbeS) == 1);
        const auto s = model.snapshot();
        CHECK(entry(s, 0x1000).state == DirectoryState::S && entry(s, 0x1040).state == DirectoryState::S);
        validate_snapshot(exclusive(geometry()), s);
    }
}

void exclusive_region_grants() {
    RegionRun run(exclusive(region_geometry()));
    const auto first = run.apply(read(0, 0, 0x1000));
    CHECK(count(first, EventKind::GrantM) == 1 && count(first, EventKind::GrantS) == 0);
    CHECK(entry(run.snapshot()).state == DirectoryState::M && entry(run.snapshot()).mask == 1);
    CHECK(cached(run.snapshot(), 0).state == CacheState::M && !cached(run.snapshot(), 0).dirty);
    CHECK(count(run.apply(read(1, 0, 0x1040)), EventKind::GrantM) == 1);
    CHECK(count(run.apply(write(2, 0, 0x11, 0x1000)), EventKind::WriteHit) == 1);
    // The other agent reads a third line: ProbeS covers the region, the dirty
    // line is written back, and the owner's clean M line is downgraded too.
    const auto shared = run.apply(read(3, 1, 0x1080));
    CHECK(count(shared, EventKind::ProbeS) == 1 && count(shared, EventKind::GrantS) == 1);
    CHECK(addresses(shared, EventKind::MemWrite) == std::vector<std::uint64_t>{0x1000});
    const std::vector<std::uint64_t> downgraded{0x1000, 0x1040};
    CHECK(addresses(shared, EventKind::Downgrade) == downgraded);
    const auto s = run.snapshot();
    CHECK(entry(s).state == DirectoryState::S && entry(s).mask == 3);
    CHECK(cached(s, 0, 0x1040).state == CacheState::S && cached(s, 1, 0x1080).state == CacheState::S);
}

void exclusive_dual_grants() {
    RegionRun run(exclusive(dual_geometry()));
    run.apply(write(0, 0, 0x11, 0x1000));
    // The owner does not hold 0x1040, so the split's line entry starts in U and
    // the reader gets GrantM.
    const auto split = run.apply(read(1, 1, 0x1040));
    check_split_order(split, EventKind::GrantM);
    CHECK(count(split, EventKind::GrantS) == 0 && count(split, EventKind::ProbeS) == 0);
    auto s = run.snapshot();
    CHECK(entry(s, 0x1040).state == DirectoryState::M && entry(s, 0x1040).mask == 2);
    CHECK(cached(s, 1, 0x1040).state == CacheState::M && !cached(s, 1, 0x1040).dirty);
    CHECK(count(run.apply(write(2, 1, 0x22, 0x1040)), EventKind::WriteHit) == 1);
    // A split on a line the owner holds still probes it and shares.
    const auto present = run.apply(read(3, 1, 0x1000));
    check_split_order(present, EventKind::GrantS);
    CHECK(count(present, EventKind::ProbeS) == 1);
    s = run.snapshot();
    CHECK(entry(s, 0x1000).state == DirectoryState::S && entry(s, 0x1000).mask == 3);
    // Region entries were already exclusive: the owner's first read of a new region.
    CHECK(count(run.apply(read(4, 0, 0x2000)), EventKind::GrantM) == 1);
}

TraceRecord handoff(std::uint32_t seq, std::uint32_t producer, std::uint32_t consumer,
                    std::uint64_t address, std::uint64_t size) {
    return {seq, producer, Op::Handoff, address, size, std::nullopt, consumer};
}

// Software mode (protocol, Software baseline): valid/dirty caches, memory
// traffic only, and HANDOFF rules 1-3.
void software_caches() {
    auto cfg = geometry(4);
    cfg.mode = Mode::Software;
    CoherenceModel model(cfg);
    // A write miss reads memory and dirties the line.
    auto r = model.apply(write(0, 1, 0x1, 0x1000, 1));
    CHECK(r.events.size() == 3 && r.events[0].kind == EventKind::DataMiss &&
          r.events[1].kind == EventKind::MemRead && r.events[2].kind == EventKind::MemData);
    CHECK(r.events[1].cause == Cause::Software && r.events[1].transaction->id == 0);
    CHECK(cached(model.snapshot(), 1).state == CacheState::M && cached(model.snapshot(), 1).dirty);
    // Without a handoff the CPU reads memory's stale zeros; nothing checks that here.
    model.apply(read(1, 0));
    model.apply(write(2, 0, 0x2, 0x1080, 1));
    // Rule 1: the accel holds dirty 0x1000, so a CPU handoff covering it fails
    // before any change, and the model can go on.
    rejects<InputError>([&] { model.apply(handoff(3, 0, 1, 0x1000, 256)); },
                        "seq 3 agent 0 address 4096: HANDOFF: consumer 1 holds dirty line 4096");
    CHECK(cached(model.snapshot(), 0, 0x1080).dirty && model.snapshot().memory.empty());
    CHECK(model.snapshot().next_seq == 3);
    // The accel hands 0x1000 back: its flush keeps the line valid and clean,
    // and the CPU's stale copy is invalidated.
    r = model.apply(handoff(3, 1, 0, 0x1000, 64));
    CHECK(r.events.size() == 4 && r.events[0].kind == EventKind::DirtyWriteback &&
          r.events[0].cause == Cause::Software && r.events[1].kind == EventKind::MemWrite &&
          r.events[2].kind == EventKind::MemAck && r.events[3].kind == EventKind::Invalidate &&
          r.events[3].agent == 0 && r.events[3].cause == Cause::Software);
    CHECK(!cached(model.snapshot(), 1).dirty && model.snapshot().memory.at(0x1000)[0] == 0x01);
    CHECK(find_cache_slot(cfg, model.snapshot().caches[0], 0x1000) == 4);
    // A range longer than the cache is scanned, still in address order: 0x1040
    // (slot 2) is flushed before 0x1080 (slot 1).
    model.apply(write(4, 0, 0x3, 0x1040, 1));
    r = model.apply(handoff(5, 0, 1, 0, 65536));
    std::vector<std::uint64_t> flushed;
    for (const auto& e : r.events) if (e.kind == EventKind::MemWrite) flushed.push_back(e.line);
    CHECK((flushed == std::vector<std::uint64_t>{0x1040, 0x1080}));
    CHECK(count(r, EventKind::Invalidate) == 1 && event(r, EventKind::Invalidate).line == 0x1000);
    validate_snapshot(cfg, model.snapshot());
    // Clean copies may differ from memory, but two dirty copies mean a missing handoff.
    auto broken = model.snapshot();
    broken.caches[0].slots[0] = {CacheState::M, true, 0x1000, Bytes(64)};
    broken.caches[1].slots[0] = {CacheState::M, true, 0x1000, Bytes(64)};
    rejects<ModelError>([&] { validate_snapshot(cfg, broken); }, "multiple dirty holders");
}

// docs/protocol.md, Range policies, invariants. No model path builds these
// states, so only hand-built snapshots show each check works; every case names
// the words it must fail with, or is accepted. Agents 0 and 1 are CPUs and 2 a
// tracked accelerator with a 4-line cache.
void range_policy_invariant_rejections() {
    auto line = geometry(8, 16);
    line.agent_count = 3;
    line.cpu_agents = 2;
    line.accel_cache_lines = 4;
    line.cache_ways = 2;
    line.range_policy = RangePolicy::Trace;
    auto dual = line;
    dual.mode = Mode::Dual;
    const std::uint64_t software_line = 0x1000, uncached_line = 0x2000, hardware_line = 0x3000;
    const std::vector<PolicyDeclaration> policies{{software_line, 256, LinePolicy::Software},
                                                  {uncached_line, 256, LinePolicy::Uncached}};
    const auto fresh = [&](const Config& c) { return CoherenceModel(c, policies).snapshot(); };
    // A clean copy (zeros, as memory) or a dirty one, in the given way of its set.
    const auto put = [](const Config& c, ModelSnapshot& s, unsigned agent, std::uint64_t at, CacheState state,
                        bool dirty, std::size_t way = 0) {
        auto& slots = s.caches.at(agent).slots;
        const auto set = at / c.line_bytes % (slots.size() / c.cache_ways);
        slots[set * c.cache_ways + way] = {state, dirty, at, Bytes(c.line_bytes, dirty ? 1 : 0)};
    };
    // text: the words the check must fail with, or "" for a snapshot it accepts.
    // Every case runs, and the group fails at the end naming each wrong one.
    std::string wrong;
    const auto expect = [&](const std::string& name, const Config& c, const ModelSnapshot& s, const std::string& text) {
        std::string outcome;
        try {
            validate_snapshot(c, s);
        } catch (const ModelError& e) {
            outcome = e.what();
        }
        ++checks;
        if (text.empty() ? !outcome.empty() : outcome.find(text) == std::string::npos)
            wrong += name + ": expected " + (text.empty() ? "accepted" : text) + ", got " +
                     (outcome.empty() ? "accepted" : outcome) + "\n";
    };
    const auto line_entry = [](ModelSnapshot& s, std::uint64_t base, DirectoryState state, std::uint32_t mask) {
        s.directory[0] = {true, base, state, mask, {}};
    };
    // A region entry with its first line present.
    const auto region_entry = [](ModelSnapshot& s, std::uint64_t base, std::uint32_t owner) {
        s.dual_regions[0].valid = true;
        s.dual_regions[0].base = base;
        s.dual_regions[0].owner = owner;
        s.dual_regions[0].presence[0] = true;
    };

    auto s = fresh(line);
    put(line, s, 0, software_line, CacheState::M, false);
    expect("a software-range copy needs no entry", line, s, "");
    put(line, s, 0, software_line, CacheState::M, true);
    put(line, s, 1, software_line, CacheState::M, false);
    expect("a stale clean software-range copy beside a dirty one", line, s, "");
    put(line, s, 1, software_line, CacheState::M, true);
    expect("two dirty software-range copies", line, s, "multiple dirty holders");
    s = fresh(line);
    put(line, s, 0, software_line, CacheState::S, false);
    expect("a software-range copy in S", line, s, "software line is not valid M");
    s = fresh(line);
    put(line, s, 0, software_line, CacheState::M, false);
    put(line, s, 0, software_line, CacheState::M, false, 1);
    expect("one cache holding a software-range line twice", line, s, "duplicate cache tag");
    s = fresh(line);
    put(line, s, 0, software_line, CacheState::M, false);
    line_entry(s, software_line, DirectoryState::M, 1);
    expect("a line entry for a software-range line", line, s, "directory entry tracks a software range");
    // Under silent, registration is only covering and a software-range copy
    // skips coverage, so only the range-policy check rejects this entry.
    auto silent = line;
    silent.clean_eviction = CleanEviction::Silent;
    s = fresh(silent);
    put(silent, s, 0, software_line, CacheState::M, false);
    line_entry(s, software_line, DirectoryState::M, 1);
    expect("a line entry for a software-range line, silent", silent, s, "directory entry tracks a software range");

    s = fresh(line);
    put(line, s, 2, uncached_line, CacheState::S, false);
    expect("an accelerator copy of an uncached-range line", line, s, "accelerator holds an uncached-range line");
    s = fresh(line);
    put(line, s, 0, uncached_line, CacheState::S, false);
    line_entry(s, uncached_line, DirectoryState::S, 0b101);
    expect("an entry that registers the accelerator for an uncached-range line", line, s,
           "directory mask names an accelerator for an uncached range");
    // The accelerator holds what it is registered for, so only the range-policy
    // checks reject this.
    put(line, s, 2, uncached_line, CacheState::S, false);
    expect("an accelerator registered for the uncached-range line it holds", line, s,
           "directory mask names an accelerator for an uncached range");
    s = fresh(line);
    put(line, s, 0, uncached_line, CacheState::M, false);
    expect("a CPU copy of an uncached-range line with no entry", line, s, "cache line has no directory coverage");
    put(line, s, 1, uncached_line, CacheState::M, false);
    line_entry(s, uncached_line, DirectoryState::M, 1);
    expect("two CPU copies of an uncached-range line, one M", line, s, "cached agent is not registered");
    s = fresh(line);
    put(line, s, 2, hardware_line, CacheState::S, false);
    line_entry(s, hardware_line, DirectoryState::S, 0b100);
    expect("an accelerator registered for a hardware line", line, s, "");

    s = fresh(dual);
    put(dual, s, 0, software_line, CacheState::M, false);
    region_entry(s, software_line, 0);
    expect("a region entry for a software region", dual, s, "region entry covers a software range");
    s = fresh(dual);
    region_entry(s, uncached_line, 2);
    expect("an uncached region owned by the accelerator", dual, s,
           "uncached range's region entry owned by an accelerator");
    s = fresh(dual);
    put(dual, s, 0, uncached_line, CacheState::S, false);
    region_entry(s, uncached_line, 0);
    expect("an S copy under a set bit of an uncached region", dual, s, "");
    // With no accelerator there is no ReadNC, so the range is tracked exactly
    // as hardware and the same S copy is wrong.
    auto cpus_only = dual;
    cpus_only.cpu_agents = 3;
    s = fresh(cpus_only);
    put(cpus_only, s, 0, uncached_line, CacheState::S, false);
    region_entry(s, uncached_line, 0);
    expect("an S copy under a set bit of an uncached region, no accelerator", cpus_only, s, "present line is not M");
    s = fresh(dual);
    put(dual, s, 0, hardware_line, CacheState::S, false);
    region_entry(s, hardware_line, 0);
    expect("an S copy under a set bit of a hardware region", dual, s, "present line is not M");
    s = fresh(dual);
    put(dual, s, 2, hardware_line, CacheState::M, false);
    region_entry(s, hardware_line, 2);
    expect("a hardware region owned by the accelerator", dual, s, "");
    check(wrong.empty(), "range-policy invariant cases:\n" + wrong);
}

// The tree layout and touch rule in docs/protocol.md, on the bits alone.
void tree_plru_order() {
    // W = 1 has no nodes and always chooses way 0.
    std::vector<bool> none;
    CHECK(plru_victim(none, 0, 1) == 0);
    plru_touch(none, 0, 1, 0);
    CHECK(none.empty());
    // W = 2 is true LRU: one bit pointing away from the last touch.
    std::vector<bool> two(1);
    CHECK(plru_victim(two, 0, 2) == 0);
    plru_touch(two, 0, 2, 0);
    CHECK(two[0] && plru_victim(two, 0, 2) == 1);
    plru_touch(two, 0, 2, 1);
    CHECK(!two[0] && plru_victim(two, 0, 2) == 0);
    // W = 4, the protocol's example: touching way 1 sets node 0 to 1, node 1 to 0.
    std::vector<bool> four(3);
    plru_touch(four, 0, 4, 1);
    CHECK((four == std::vector<bool>{true, false, false}) && plru_victim(four, 0, 4) == 2);
    // Victims after each touch of 0, 1, 2, 3 from reset.
    four.assign(3, false);
    const std::size_t victims[] = {2, 2, 0, 0};
    for (std::size_t way = 0; way < 4; ++way) {
        plru_touch(four, 0, 4, way);
        CHECK(plru_victim(four, 0, 4) == victims[way]);
    }
    // Touching 0 then 2 leaves node 1 pointing at way 1.
    four.assign(3, false);
    plru_touch(four, 0, 4, 0);
    plru_touch(four, 0, 4, 2);
    CHECK((four == std::vector<bool>{false, true, true}) && plru_victim(four, 0, 4) == 1);
    // W = 8: touching every way in order makes way 0 the victim, as LRU would.
    std::vector<bool> eight(7);
    for (std::size_t way = 0; way < 8; ++way) plru_touch(eight, 0, 8, way);
    CHECK(plru_victim(eight, 0, 8) == 0);
    plru_touch(eight, 0, 8, 0);
    CHECK(plru_victim(eight, 0, 8) == 4);
    // Set s's bits start at s * (W - 1); touching set 1 leaves set 0 alone.
    std::vector<bool> sets(6);
    plru_touch(sets, 1, 4, 0);
    CHECK((sets == std::vector<bool>{false, false, false, true, true, false}));
    CHECK(plru_victim(sets, 0, 4) == 0 && plru_victim(sets, 1, 4) == 2);
}

// The H3 hash against decision 0012 (H3 constants): its bucket table, a few
// rows' low 24 bits (bits = 2^24 gives row j at x = 2^j), and linearity.
void filter_hash() {
    const std::uint64_t buckets[16][4] = {
        {0, 0, 0, 0}, {7, 0, 15, 0}, {4, 1, 4, 9}, {3, 1, 11, 9}, {7, 7, 15, 7}, {0, 7, 0, 7},
        {3, 6, 11, 14}, {4, 6, 4, 14}, {4, 3, 12, 3}, {3, 3, 3, 3}, {0, 2, 8, 10}, {7, 2, 7, 10},
        {3, 4, 3, 4}, {4, 4, 12, 4}, {7, 5, 7, 13}, {0, 5, 8, 13}};
    for (std::uint64_t x = 0; x < 16; ++x)
        CHECK(filter_bucket(x, 0, 8) == buckets[x][0] && filter_bucket(x, 1, 8) == buckets[x][1] &&
              filter_bucket(x, 0, 16) == buckets[x][2] && filter_bucket(x, 1, 16) == buckets[x][3]);
    const std::uint64_t bits = std::uint64_t{1} << 24;
    CHECK(filter_bucket(1, 0, bits) == 0x1dcdaf && filter_bucket(std::uint64_t{1} << 31, 0, bits) == 0xe40225);
    CHECK(filter_bucket(1, 1, bits) == 0x63bab0 && filter_bucket(std::uint64_t{1} << 31, 1, bits) == 0xbb18fb);
    CHECK(filter_bucket(std::uint64_t{1} << 32, 0, bits) == 0); // Only bits 0..31 of x count.
    CHECK(filter_bucket(0x2a5, 1, 1024) == (filter_bucket(0x2a0, 1, 1024) ^ filter_bucket(0x5, 1, 1024)));
}

// The pool index (docs/protocol.md, Pool index) against the hand table of
// workloads/tests/README.md (Hashed pool index, Index values): rows of S, u and
// the hash set. modulo gives u mod S; for each tag the S units go to S different
// sets; at S = 1 every unit is set 0.
void pool_index() {
    const std::uint64_t rows[][3] = {
        {4, 0, 0}, {4, 4, 3}, {4, 5, 2}, {4, 8, 0}, {4, 12, 3}, {4, 64, 3}, {4, 65, 2}, {4, 256, 1}, {4, 257, 0},
        {16, 0, 0}, {16, 16, 15}, {16, 17, 14}, {16, 20, 11}, {16, 32, 4}, {16, 48, 11}, {16, 64, 15},
        {16, 80, 0}, {16, 256, 11}, {16, 257, 10}};
    for (const auto& row : rows) {
        check(table_set(PoolIndex::Hash, row[1], row[0]) == row[2],
              "hash set of u " + std::to_string(row[1]) + " at S " + std::to_string(row[0]));
        CHECK(table_set(PoolIndex::Modulo, row[1], row[0]) == row[1] % row[0]);
    }
    for (const std::uint64_t sets : {4, 16})
        for (std::uint64_t tag = 0; tag < 40; ++tag) {
            std::vector<bool> used(sets);
            for (std::uint64_t low = 0; low < sets; ++low)
                used.at(table_set(PoolIndex::Hash, tag * sets + low, sets)) = true;
            CHECK(std::find(used.begin(), used.end(), false) == used.end());
        }
    for (const std::uint64_t u : {0, 1, 17, 1000})
        CHECK(table_set(PoolIndex::Hash, u, 1) == 0 && table_set(PoolIndex::Modulo, u, 1) == 0);

    // In a hashed 8-slot 2-way pool, region G (region number 16, tag 4) is in set
    // 3, slots 6 and 7; in its modulo set 0 it breaks the invariant.
    auto pool = dual_geometry();
    pool.dual_pool_entries = 8;
    pool.dual_pool_ways = 2;
    pool.dual_pool_index = PoolIndex::Hash;
    RegionRun hashed(pool);
    hashed.apply(read(0, 0, 0x1000));
    auto s = hashed.snapshot();
    CHECK(s.dual_regions[6].valid && s.dual_regions[6].base == 0x1000);
    std::swap(s.dual_regions[0], s.dual_regions[6]);
    rejects<ModelError>([&] { validate_snapshot(pool, s); }, "region entry is in the wrong set");
    pool.dual_pool_index = PoolIndex::Modulo;
    validate_snapshot(pool, s);

    // A skewed pool's way w uses hash w (docs/protocol.md, Skewed pool): 0022's
    // Q[2] and Q[3] rows j = 0-7, and a hash past the looked-up rows from
    // splitmix64 directly; way 0 is the hashed index.
    const std::uint32_t q[2][8] = {
        {0x6c6ad50e, 0x3e46f143, 0x99a4fc72, 0x8a8bb259, 0xaed5bdfc, 0x8d8553c0, 0x8c4064c0, 0x1d86a66f},
        {0x897b2307, 0x6343e5c3, 0x9eba2304, 0x6bd1a506, 0x00a05f50, 0x0385cdbc, 0xd78101da, 0x6ca266ac}};
    for (std::size_t hash = 2; hash < 4; ++hash)
        for (std::size_t j = 0; j < 8; ++j)
            CHECK(filter_bucket(std::uint64_t{1} << j, hash, std::uint64_t{1} << 32) == q[hash - 2][j]);
    std::uint64_t state = 0, z = 0;
    for (std::uint64_t n = 0; n < 32 * 40 + 6; ++n) state += 0x9E3779B97F4A7C15ULL; // Output 32 * 40 + 5 + 1.
    z = (state ^ (state >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    CHECK(filter_bucket(std::uint64_t{1} << 5, 40, std::uint64_t{1} << 32) == static_cast<std::uint32_t>(z ^ (z >> 31)));
    // workloads/tests/README.md, Way 2's hash: rows of R0, R19, R3 and R4 in ways 0-3 at S = 4.
    const std::uint64_t skew_rows[][5] = {{0, 0, 0, 0, 0}, {19, 0, 0, 1, 3}, {3, 3, 3, 3, 3}, {4, 3, 0, 2, 3}};
    for (const auto& row : skew_rows)
        for (std::size_t way = 0; way < 4; ++way)
            check(pool_row(row[0], 4, way) == row[way + 1],
                  "row of u " + std::to_string(row[0]) + " in way " + std::to_string(way));
    for (const std::uint64_t u : {0, 4, 17, 1000}) CHECK(pool_row(u, 4, 0) == table_set(PoolIndex::Hash, u, 4));
    for (std::size_t way = 0; way < 64; ++way) CHECK(pool_row(1000, 1, way) == 0);
}

// Set placement, set-local victims and per-set state in the model.
void set_lookup() {
    const auto line = [](std::uint64_t n) { return 0x1000 + 64 * n; }; // Line number 64 + n, set n % 2.
    // Caches of 4 lines with 2 ways: set 0 holds even lines in slots 0-1, set 1 odd lines in 2-3.
    auto cfg = geometry(4, 8);
    cfg.cache_ways = 2;
    CoherenceModel rr(cfg);
    for (const std::uint64_t n : {0, 2}) rr.apply(read(static_cast<std::uint32_t>(n / 2), 0, line(n)));
    auto evicting = rr.apply(read(2, 0, line(4)));
    CHECK(event(evicting, EventKind::PutS).line == line(0)); // Set 1 is still empty.
    rr.apply(read(3, 0, line(1)));
    auto s = rr.snapshot();
    CHECK(s.caches[0].slots[0].line == line(4) && s.caches[0].slots[1].line == line(2));
    CHECK(s.caches[0].slots[2].line == line(1) && s.caches[0].slots[3].state == CacheState::I);
    CHECK((s.caches[0].replacement.next_way == std::vector<std::size_t>{1, 1}));
    // A hit moves no round_robin pointer; the next victim in set 0 is way 1.
    rr.apply(read(4, 0, line(4)));
    CHECK(event(rr.apply(read(5, 0, line(6))), EventKind::PutS).line == line(2));
    // A copy in the wrong set is an invariant failure.
    s = rr.snapshot();
    std::swap(s.caches[0].slots[1], s.caches[0].slots[3]);
    rejects<ModelError>([&] { validate_snapshot(cfg, s); }, "cache line is in the wrong set");

    // One set of 4 ways: after fills of ways 0-3 and hits on lines 1 then 0,
    // round_robin replaces way 0 (its pointer) and tree_plru way 2.
    for (const auto policy : {Replacement::RoundRobin, Replacement::TreePlru}) {
        auto one_set = geometry(4, 16);
        one_set.replacement = policy;
        CoherenceModel model(one_set);
        std::uint32_t seq = 0;
        for (const std::uint64_t n : {0, 1, 2, 3, 1, 0}) model.apply(read(seq++, 0, line(n)));
        const auto victim = event(model.apply(read(seq++, 0, line(4))), EventKind::PutS).line;
        CHECK(victim == (policy == Replacement::RoundRobin ? line(0) : line(2)));
        // An invalidation touches nothing: tree_plru refills the freed way first.
        model.apply(write(seq++, 1, 5, line(1)));
        const auto refill = model.apply(read(seq++, 0, line(5)));
        CHECK(count(refill, EventKind::PutS) == 0 && model.snapshot().caches[0].slots[1].line == line(5));
    }

    // A region's lines fall in different sets; a probe still finds them all, in address order.
    auto region = geometry(4, 8);
    region.mode = Mode::Region;
    region.cache_ways = 2;
    CoherenceModel coarse(region);
    for (std::uint32_t n = 0; n < 4; ++n) coarse.apply(write(n, 0, n + 1, line(3 - n)));
    const auto probed = coarse.apply(write(4, 1, 9, line(1)));
    std::vector<std::uint64_t> invalidated, written;
    for (const auto& e : probed.events) {
        if (e.kind == EventKind::Invalidate) invalidated.push_back(e.line);
        if (e.kind == EventKind::MemWrite) written.push_back(e.line);
    }
    const std::vector<std::uint64_t> in_order{line(0), line(1), line(2), line(3)};
    CHECK(invalidated == in_order && written == in_order);

    // Dual tree_plru: a demand whose line entry takes precedence still touches the
    // region entry it finds. One region set of 2 ways holds the CPU's regions
    // 0x1000 (way 0) and 0x1100 (way 1); the CPU's read of 0x1040, tracked by a
    // line entry since the accel's split, touches way 0, so the next region
    // allocation evicts 0x1100.
    auto dual = geometry(4, 4);
    dual.mode = Mode::Dual;
    dual.directory_region_entries = dual.directory_region_ways = 2;
    dual.replacement = Replacement::TreePlru;
    CoherenceModel touched(dual);
    touched.apply(read(0, 0, 0x1000));
    touched.apply(read(1, 1, 0x1040)); // Split: line entry for 0x1040.
    touched.apply(read(2, 0, 0x1100));
    touched.apply(read(3, 0, 0x1040)); // Line entry wins; region 0x1000 is touched.
    const auto evicted = touched.apply(read(4, 1, 0x1200));
    CHECK(event(evicted, EventKind::DirectoryEvict).line == 0x1100);
    CHECK(event(evicted, EventKind::ProbeI).agent == 0 && event(evicted, EventKind::ProbeI).line == 0x1100);
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"cold", cold_and_validation}, {"private", private_hits_and_upgrade},
        {"sharing", dirty_sharing_and_handoff}, {"writers", shared_read_and_dirty_writer},
        {"releases", cache_releases}, {"directory", inclusive_directory_replacement},
        {"invariants", invariant_rejections}, {"region-registration", region_registration},
        {"region-sharing", region_sharing_and_boundaries}, {"region-probes", region_ordered_probes},
        {"region-promotion", region_upgrade_promotion}, {"region-owner", region_owner_miss},
        {"region-releases", region_release_rules}, {"region-replacement", region_inclusive_replacement},
        {"region-invariants", region_invariant_rejections}, {"region-one-line", region_single_line_units},
        {"region-buffer-tags", region_buffer_tags},
        {"sectored-invariants", sectored_invariant_rejections},
        {"dual-private", dual_private_regions}, {"dual-releases", dual_release_rules},
        {"dual-replacement", dual_region_replacement}, {"dual-line-releases", dual_line_entry_releases},
        {"dual-present-splits", dual_present_splits}, {"dual-absent-splits", dual_absent_splits},
        {"dual-split-free", dual_split_frees_region}, {"dual-split-victim", dual_split_victim},
        {"dual-replacement-lines", dual_replacement_keeps_line_entries},
        {"dual-invariants", dual_invariant_rejections},
        {"dual-variant-invariants", dual_variant_invariant_rejections},
        {"probe-filter-invariants", probe_filter_invariant_rejections},
        {"non-inclusive-invariants", non_inclusive_invariant_rejections},
        {"exclusive-line", exclusive_line_grants}, {"exclusive-region", exclusive_region_grants},
        {"exclusive-dual", exclusive_dual_grants},
        {"tree-plru", tree_plru_order}, {"sets", set_lookup}, {"software", software_caches},
        {"range-policy-invariants", range_policy_invariant_rejections},
        {"filter-hash", filter_hash}, {"pool-index", pool_index}};
    unsigned ran = 0;
    for (const auto& test : tests) {
        if (argc == 2 && test.first != argv[1]) continue;
        try { test.second(); }
        catch (const std::exception& e) { std::cerr << test.first << ": FAIL: " << e.what() << '\n'; return 1; }
        ++ran;
        std::cout << test.first << ": PASS\n";
    }
    if (argc > 2 || ran == 0) { std::cerr << "invalid test selection\n"; return 1; }
    std::cout << "coherence core tests: PASS (" << ran << " groups, " << checks << " checks)\n";
}
