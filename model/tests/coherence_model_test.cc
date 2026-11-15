#include "dgc/scoreboard.hpp"

#include <algorithm>
#include <functional>
#include <iostream>
#include <string>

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
    CHECK(s.dual_regions.empty() && s.dual_region_next_slot == 0);
    validate_snapshot(cfg, s);
    auto software = cfg;
    software.mode = Mode::Software;
    rejects<InputError>([&] { CoherenceModel unused(software); }, "line, region, and dual");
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
    CHECK(s.memory.empty() && s.next_seq == 0 && s.directory_next_slot == 0);
    CHECK(s.next_transaction_id[0] == 0 && s.caches[0].next_slot == 0);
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
    CHECK(model.snapshot().caches[0].next_slot == before.caches[0].next_slot);
    CHECK(model.snapshot().directory_next_slot == before.directory_next_slot);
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
    broken([](auto& s) { s.caches[0].next_slot = 2; });
    broken([](auto& s) { s.directory_next_slot = 4; });
    broken([](auto& s) { s.caches[0].slots[0].state = CacheState::M; });
    broken([](auto& s) { s.memory[0x1000] = Bytes(63, 0); });
    // Snapshot is a copy: corrupting it must not alter the live model.
    CHECK(model.apply(read(1, 0)).read_bytes == Bytes(8, 0));
}

void region_registration() {
    auto cfg = geometry();
    cfg.mode = Mode::Region;
    cfg.directory_region_entries = 2;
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
    cfg.directory_region_entries = regions;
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
    CHECK(run.snapshot().directory_next_slot == 1);
    run.apply(read(2, 1, 0x1100));
    CHECK(entry(run.snapshot(), 0x1100).mask == 2);
    CHECK(run.snapshot().directory_next_slot == 0);
    run.model.reset();
    CHECK(run.snapshot().directory.size() == 2 && run.snapshot().directory_next_slot == 0);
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
    const auto pointer = run.snapshot().directory_next_slot;
    released = run.apply(read(3, 0, 0x1140));
    CHECK(count(released, EventKind::PutM) == 1);
    CHECK(event(released, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(run.snapshot().directory_next_slot == pointer);
    const auto s = run.snapshot();
    CHECK(std::none_of(s.directory.begin(), s.directory.end(),
                      [](const DirectoryEntry& e) { return e.valid && e.base == 0x1000; }));
    CHECK(entry(run.snapshot(), 0x1100).mask == 1);

    RegionRun only(region_geometry(1, 3));
    only.apply(write(0, 0, 0x33, 0x1000));
    const auto next = only.apply(read(1, 0, 0x1040));
    CHECK(position(next, EventKind::ReleaseAck) < position(next, EventKind::GetS));
    CHECK(count(next, EventKind::GrantS) == 1 && count(next, EventKind::GrantM) == 0);
    CHECK(only.snapshot().directory_next_slot == 2); // Free did not reset or advance it.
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
    CHECK(no_line_entries(s) && s.dual_region_next_slot == 1);
    const auto hit = run.apply(write(1, 0, 0x11));
    CHECK(hit.events.size() == 1 && hit.events[0].kind == EventKind::WriteHit);
    // The owner's miss on another line of its region sets that line's bit.
    const auto owner_miss = run.apply(read(2, 0, 0x1040));
    CHECK(count(owner_miss, EventKind::DirectoryAllocate) == 0 && count(owner_miss, EventKind::GrantM) == 1);
    CHECK(count(owner_miss, EventKind::ProbeS) == 0 && count(owner_miss, EventKind::ProbeI) == 0);
    s = run.snapshot();
    CHECK(region(s).presence == std::vector<bool>({true, true, false, false}));
    CHECK(cached(s, 0, 0x1040).state == CacheState::M && s.dual_region_next_slot == 1);
    run.apply(write(3, 1, 0x22, 0x1100));
    s = run.snapshot();
    CHECK(region(s, 0x1100).owner == 1 && s.dual_region_next_slot == 0 && no_line_entries(s));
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
    const auto pointer = run.snapshot().dual_region_next_slot;
    released = run.apply(read(4, 0, 0x1140)); // Releases 0x1080, the region's last present line.
    CHECK(event(released, EventKind::DirectoryFree).table == DirectoryTable::Region);
    CHECK(event(released, EventKind::DirectoryFree).line == 0x1000);
    CHECK(position(released, EventKind::DirectoryFree) < position(released, EventKind::ReleaseAck));
    const auto s = run.snapshot();
    CHECK(s.dual_region_next_slot == pointer);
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
    CHECK(!refilled.dual_regions[0].valid && refilled.dual_region_next_slot == 0);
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
    CHECK(s.dual_region_next_slot == 1 && entry(s).mask == 2);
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
    cfg.directory_line_entries = 1;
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
    broken([](auto& s) { s.dual_region_next_slot = 2; }, "region table pointer out of bounds");
    broken([](auto& s) { s.dual_regions.pop_back(); }, "region table capacity mismatch");
    broken([&](auto& s) {
        for (auto& slot : s.caches[0].slots) if (slot.line == 0x1040) slot.state = CacheState::S;
    }, "present line is not M");
    // A region entry and a line entry for another line of its region coexist,
    // but one line is never tracked by both.
    auto coexist = valid;
    at(coexist).presence[1] = false;
    coexist.directory[0] = {true, 0x1040, DirectoryState::M, 1};
    validate_snapshot(cfg, coexist);
    at(coexist).presence[1] = true;
    rejects<ModelError>([&] { validate_snapshot(cfg, coexist); }, "both a line entry and a presence bit");
    rejects<ModelError>([&] { validate_snapshot(geometry(4), valid); }, "region table outside dual mode");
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
        {"dual-private", dual_private_regions}, {"dual-releases", dual_release_rules},
        {"dual-replacement", dual_region_replacement}, {"dual-line-releases", dual_line_entry_releases},
        {"dual-present-splits", dual_present_splits}, {"dual-absent-splits", dual_absent_splits},
        {"dual-split-free", dual_split_frees_region}, {"dual-split-victim", dual_split_victim},
        {"dual-replacement-lines", dual_replacement_keeps_line_entries},
        {"dual-invariants", dual_invariant_rejections},
        {"exclusive-line", exclusive_line_grants}, {"exclusive-region", exclusive_region_grants},
        {"exclusive-dual", exclusive_dual_grants}};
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
