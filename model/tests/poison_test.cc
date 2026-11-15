#include "dgc/replay.hpp"

#include <cstdlib>
#include <functional>
#include <iostream>
#include <new>
#include <string>

// This binary replaces the global allocation functions so one allocation can be
// made to fail on demand. It is a separate executable so no other test sees it.
// The production core has no failure-injection hooks; the only way to reach its
// internal-failure path from outside is to starve it of memory.
namespace {
// Number of allocations left before the failing one; 0 means disarmed.
// Disarming on the throw lets error reporting (which allocates strings) run.
unsigned long countdown = 0;
unsigned long injected = 0;

void* allocate(std::size_t size) {
    if (countdown != 0 && --countdown == 0) {
        ++injected;
        throw std::bad_alloc();
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}
} // namespace

void* operator new(std::size_t size) { return allocate(size); }
void* operator new[](std::size_t size) { return allocate(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
using namespace dgc;
unsigned checks = 0;
void check(bool condition, const std::string& text) {
    ++checks;
    if (!condition) throw std::runtime_error(text);
}
#define CHECK(condition) check((condition), #condition)

constexpr unsigned long sweep_bound = 500;
// replay() also allocates for its scoreboard and per-record snapshots.
constexpr unsigned long replay_sweep_bound = 20000;

void arm(unsigned long n) { countdown = n; }
void disarm() { countdown = 0; }

// Two agents, fully associative tables, and the default protocol options.
Config geometry(std::uint64_t cache, std::uint64_t directory) {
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
              std::string("missing error context '") + context + "': " + e.what());
        return;
    }
    throw std::runtime_error("did not reject: " + context);
}

void expect_cold(const Config& cfg, const ModelSnapshot& s) {
    CHECK(s.memory.empty() && s.next_seq == 0);
    CHECK(s.next_transaction_id[0] == 0 && s.next_transaction_id[1] == 0);
    CHECK(s.directory_replacement.next_way[0] == 0 && s.directory.size() == cfg.directory_line_entries);
    for (const auto& cache : s.caches) {
        CHECK(cache.replacement.next_way[0] == 0 && cache.slots.size() == cfg.cpu_cache_lines);
        for (const auto& slot : cache.slots) CHECK(slot.state == CacheState::I && !slot.dirty);
    }
    for (const auto& slot : s.directory) CHECK(!slot.valid);
    validate_snapshot(cfg, s);
}

struct Scenario {
    const char* name;
    Config config;
    std::vector<TraceRecord> warmup;
    TraceRecord armed; // Applied with the failure armed; seq follows the warm-up.
};

// Each scenario ends with dirty data that the armed record must write back, so
// a failure can land between mutations: probes, memory writes, releases,
// directory replacement, grants and the final snapshot validation.
std::vector<Scenario> scenarios() {
    return {
        {"probe", geometry(2, 4), {write(0, 0, 0x1122334455667788ULL)}, read(1, 1)},
        {"cache-replacement", geometry(1, 4), {write(0, 0, 0x1122334455667788ULL)},
         write(1, 0, 0x99, 0x1040)},
        {"directory-replacement", geometry(1, 1), {write(0, 0, 0x1122334455667788ULL)},
         write(1, 1, 0x99, 0x1040)},
    };
}

unsigned long failures_injected = 0;

void poison_sweep(const Scenario& scenario) {
    unsigned long first_clean = 0, failed_runs = 0;
    for (unsigned long n = 1; n <= sweep_bound; ++n) {
        CoherenceModel model(scenario.config);
        for (const auto& record : scenario.warmup) model.apply(record);
        const auto cause = injected;
        bool completed = false;
        std::string what;
        arm(n);
        try {
            model.apply(scenario.armed);
            completed = true;
        } catch (const ModelError& e) {
            disarm();
            what = e.what();
        } catch (const std::bad_alloc&) {
            disarm();
            throw std::runtime_error(std::string(scenario.name) + ": bare bad_alloc escaped apply");
        }
        disarm();
        if (completed) {
            CHECK(injected == cause); // An uninjected run cannot have failed.
            first_clean = n;
            break;
        }
        ++failed_runs;
        CHECK(injected == cause + 1);
        ++failures_injected;
        CHECK(what.find("seq " + std::to_string(scenario.armed.seq)) != std::string::npos);
        const auto next = read(scenario.armed.seq + 1, 0);
        rejects<ModelError>([&] { model.apply(next); }, "cold reset required");
        rejects<ModelError>([&] { model.snapshot(); }, "cold reset required");
        // The rejected calls must not have lifted the poison.
        rejects<ModelError>([&] { model.snapshot(); }, "cold reset required");
        model.reset();
        expect_cold(scenario.config, model.snapshot());
        // The dirty warm-up data was discarded, not written back.
        const auto fresh = model.apply(read(0, 0));
        CHECK(fresh.read_bytes == Bytes(8, 0));
        bool first_id = false;
        for (const auto& e : fresh.events)
            if (e.kind == EventKind::GetS) first_id = e.transaction && e.transaction->id == 0;
        CHECK(first_id);
    }
    CHECK(first_clean != 0); // The sweep bound covers every allocation of the record.
    CHECK(failed_runs + 1 == first_clean);
    CHECK(failed_runs >= 1);
    std::cout << "  " << scenario.name << ": " << failed_runs << " injected failures\n";
}

void poison() {
    for (const auto& scenario : scenarios()) {
        try { poison_sweep(scenario); }
        catch (const std::exception& e) {
            throw std::runtime_error(std::string(scenario.name) + ": " + e.what());
        }
    }
    CHECK(failures_injected >= 3);
}

void replay_poison() {
    // Directory and cache of one entry each, so replay exercises releases,
    // writebacks, probes and replacement on top of its own setup allocations.
    const auto cfg = geometry(1, 1);
    const std::vector<TraceRecord> records{write(0, 0, 0x1122334455667788ULL), read(1, 1),
                                           write(2, 0, 0x99, 0x1040), read(3, 1, 0x1040)};
    const auto baseline = replay(cfg, records);
    CHECK(baseline.completed_records == 4);
    CHECK(baseline.counters.read_ops == 2 && baseline.counters.write_ops == 2);
    unsigned long first_clean = 0, failed_runs = 0, model_errors = 0;
    for (unsigned long n = 1; n <= replay_sweep_bound; ++n) {
        const auto cause = injected;
        bool completed = false;
        bool model_error = false;
        std::uint64_t completed_records = 0, memory_writes = 0;
        arm(n);
        try {
            const auto result = replay(cfg, records);
            disarm();
            completed = true;
            completed_records = result.completed_records;
            memory_writes = result.counters.memory_line_writes;
        } catch (const ModelError&) {
            model_error = true;
        } catch (const std::exception&) {
            // A failure in setup, before any record ran, may surface as a
            // different type; it still must not yield a result.
        }
        disarm();
        if (completed) {
            CHECK(injected == cause);
            CHECK(completed_records == 4);
            CHECK(memory_writes == baseline.counters.memory_line_writes);
            first_clean = n;
            break;
        }
        CHECK(injected == cause + 1); // The only way replay fails here is the injection.
        ++failed_runs;
        ++failures_injected;
        if (model_error) ++model_errors;
        // Every call builds a cold core: a failed run leaves nothing behind.
        const auto again = replay(cfg, records);
        CHECK(again.completed_records == 4);
        CHECK(again.counters.read_ops == baseline.counters.read_ops);
        CHECK(again.counters.write_ops == baseline.counters.write_ops);
        CHECK(again.counters.cache_data_misses == baseline.counters.cache_data_misses);
        CHECK(again.counters.memory_line_reads == baseline.counters.memory_line_reads);
        CHECK(again.counters.memory_line_writes == baseline.counters.memory_line_writes);
        CHECK(again.counters.dirty_writeback_lines.cache_replacement ==
              baseline.counters.dirty_writeback_lines.cache_replacement);
        CHECK(again.counters.invalidated_lines.directory_replacement ==
              baseline.counters.invalidated_lines.directory_replacement);
    }
    CHECK(first_clean != 0);
    CHECK(failed_runs >= 1);
    // Failures landing inside the record loop must be reported as ModelError.
    CHECK(model_errors >= 1);
    std::cout << "  replay: " << failed_runs << " injected failures, " << model_errors
              << " reported as ModelError\n";
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"poison", poison}, {"replay", replay_poison}};
    unsigned ran = 0;
    for (const auto& test : tests) {
        if (argc == 2 && test.first != argv[1]) continue;
        try { test.second(); }
        catch (const std::exception& e) {
            disarm();
            std::cerr << test.first << ": FAIL: " << e.what() << '\n';
            return 1;
        }
        ++ran;
        std::cout << test.first << ": PASS\n";
    }
    if (argc > 2 || ran == 0) { std::cerr << "invalid test selection\n"; return 1; }
    std::cout << "poison tests: PASS (" << ran << " groups, " << checks << " checks)\n";
}
