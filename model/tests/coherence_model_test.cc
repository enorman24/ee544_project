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
    return {Mode::Line, 65536, 64, 4, cache, directory, 4, 0};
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
    validate_snapshot(cfg, s);
    for (const auto mode : {Mode::Dual, Mode::Software}) {
        auto other = cfg;
        other.mode = mode;
        rejects<InputError>([&] { CoherenceModel unused(other); }, "line");
    }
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
    CHECK(run.snapshot().directory.size() == 2);
    run.apply(read(0, 0, 0x1000));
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
        {"region-invariants", region_invariant_rejections}, {"region-one-line", region_single_line_units}};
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
