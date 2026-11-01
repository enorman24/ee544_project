#include "dgc/line_model.hpp"
#include "../src/transaction_id.hpp"

#include <algorithm>
#include <functional>
#include <iostream>
#include <limits>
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
    return {1, Mode::Line, 2, 32, 65536, 64, 4, cache, directory, 4,
            "global_serial", "round_robin", "zero", 0};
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
    for (const auto& slot : s.directory) if (slot.valid && slot.line == line) return slot;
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
    LineModel model(cfg);
    auto s = model.snapshot();
    CHECK(s.memory.empty() && s.next_seq == 0);
    CHECK(s.caches[0].slots.size() == 2 && s.directory.size() == 4);
    CHECK(s.next_transaction_id[0] == 0 && s.next_transaction_id[1] == 0);
    validate_snapshot(cfg, s);
    for (const auto mode : {Mode::Region, Mode::Dual, Mode::Software}) {
        auto other = cfg;
        other.mode = mode;
        rejects<InputError>([&] { LineModel unused(other); }, "line");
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
    LineModel model(geometry());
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
    LineModel model(geometry());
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
    LineModel model(geometry());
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
    LineModel model(geometry(1, 2));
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
    LineModel model(geometry(2, 1));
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
    LineModel model(cfg);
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
    broken([](auto& s) { s.directory[1] = s.directory[0]; });
    broken([](auto& s) { s.caches[0].slots[1] = s.caches[0].slots[0]; });
    broken([](auto& s) { s.caches[0].next_slot = 2; });
    broken([](auto& s) { s.directory_next_slot = 4; });
    broken([](auto& s) { s.caches[0].slots[0].state = CacheState::M; });
    broken([](auto& s) { s.memory[0x1000] = Bytes(63, 0); });
    broken([](auto& s) { s.next_transaction_id[0] = 0x100000001ULL; });
    // Snapshot is a copy: corrupting it must not alter the live model.
    CHECK(model.apply(read(1, 0)).read_bytes == Bytes(8, 0));
}

void id_exhaustion() {
    std::uint64_t next = 0;
    CHECK(model_detail::allocate_transaction_id(next) == 0 && next == 1);
    next = std::numeric_limits<std::uint32_t>::max();
    CHECK(model_detail::allocate_transaction_id(next) == 0xffffffffU);
    CHECK(next == 0x100000000ULL);
    rejects<ModelError>([&] { model_detail::allocate_transaction_id(next); }, "exhausted");
    CHECK(next == 0x100000000ULL);
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"cold", cold_and_validation}, {"private", private_hits_and_upgrade},
        {"sharing", dirty_sharing_and_handoff}, {"writers", shared_read_and_dirty_writer},
        {"releases", cache_releases}, {"directory", inclusive_directory_replacement},
        {"invariants", invariant_rejections}, {"ids", id_exhaustion}};
    unsigned ran = 0;
    for (const auto& test : tests) {
        if (argc == 2 && test.first != argv[1]) continue;
        try { test.second(); }
        catch (const std::exception& e) { std::cerr << test.first << ": FAIL: " << e.what() << '\n'; return 1; }
        ++ran;
        std::cout << test.first << ": PASS\n";
    }
    if (argc > 2 || ran == 0) { std::cerr << "invalid test selection\n"; return 1; }
    std::cout << "line core tests: PASS (" << ran << " groups, " << checks << " checks)\n";
}
