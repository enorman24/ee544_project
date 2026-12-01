#include "dgc/config.hpp"
#include "dgc/trace.hpp"

#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

unsigned checks = 0;

void check(bool condition, const std::string& what) {
    ++checks;
    if (!condition) throw std::runtime_error(what);
}
#define CHECK(condition) check((condition), #condition)

const std::string config_text =
    "mode: line\nmemory_bytes: 65536\nline_bytes: 64\nregion_lines: 4\n"
    "agent_count: 2\ncpu_agents: 1\ncpu_cache_lines: 8\naccel_cache_lines: 8\ncache_ways: 8\n"
    "directory_line_entries: 16\ndirectory_line_ways: 16\n"
    "directory_region_entries: 4\ndirectory_region_ways: 4\nreplacement: round_robin\n"
    "read_grant: shared\ndirty_transfer: memory\nupgrade_grant: data\nclean_eviction: notify\n"
    "owner_bypass_entries: 0\nowner_bypass_ways: 1\nregion_entry: coarse\n"
    "dual_merge: none\ndual_pool_entries: 0\ndual_pool_ways: 1\ndual_pool_index: modulo\n"
    "region_victim_probe: per_line\nregion_fill: none\n"
    "bypass_resync: none\nbypass_filter_bits: 0\nsplit_filter_bits: 0\nsplit_filter_period: 1\n"
    "filter_hashes: 2\nhidden_filter_buckets: 0\nhidden_filter_counter_bits: 4\nseed: 0\n";

std::string changed(const std::string& key, const std::string& value, std::string text = config_text) {
    const auto begin = text.find(key + ": ");
    if (begin == std::string::npos) throw std::runtime_error("bad test key");
    text.replace(begin, text.find('\n', begin) - begin, key + ": " + value);
    return text;
}

dgc::Config config(const std::string& text = config_text) {
    std::istringstream input(text);
    return dgc::parse_config(input);
}

std::vector<dgc::TraceRecord> trace(const std::string& text,
                                  const dgc::Config& cfg = config()) {
    std::istringstream input(text);
    return dgc::parse_trace(input, cfg);
}

void rejects(const std::function<void()>& action, const std::string& context) {
    try { action(); }
    catch (const dgc::InputError& error) {
        check(std::string(error.what()).find(context) != std::string::npos,
              "missing diagnostic context '" + context + "': " + error.what());
        return;
    }
    throw std::runtime_error("accepted invalid input: " + context);
}

void handoff_parsing() {
    std::ifstream cfg_input("configs/default.yml");
    CHECK(cfg_input.is_open());
    const auto cfg = dgc::parse_config(cfg_input);
    CHECK(cfg.mode == dgc::Mode::Line);
    CHECK(cfg.memory_bytes == 65536 && cfg.line_bytes == 64 && cfg.region_lines == 4);
    CHECK(cfg.agent_count == 2 && cfg.cpu_agents == 1);
    CHECK(cfg.cpu_cache_lines == 8 && cfg.accel_cache_lines == 8 && cfg.cache_ways == 8);
    CHECK(cfg.directory_line_entries == 16 && cfg.directory_line_ways == 16);
    CHECK(cfg.directory_region_entries == 4 && cfg.directory_region_ways == 4 && cfg.seed == 0);
    CHECK(cfg.replacement == dgc::Replacement::RoundRobin && cfg.read_grant == dgc::ReadGrant::Shared);
    CHECK(cfg.dirty_transfer == dgc::DirtyTransfer::Memory && cfg.upgrade_grant == dgc::UpgradeGrant::Data);
    CHECK(cfg.clean_eviction == dgc::CleanEviction::Notify);
    CHECK(cfg.owner_bypass_entries == 0 && cfg.owner_bypass_ways == 1);
    CHECK(cfg.region_entry == dgc::RegionEntryFormat::Coarse && !dgc::sectored_region(cfg));
    CHECK(cfg.dual_merge == dgc::DualMerge::None && cfg.dual_pool_entries == 0 && cfg.dual_pool_ways == 1);
    CHECK(cfg.region_fill == dgc::RegionFill::None && !dgc::region_fill(cfg));
    CHECK(cfg.bypass_resync == dgc::BypassResync::None && cfg.bypass_filter_bits == 0 && cfg.split_filter_bits == 0 &&
          cfg.split_filter_period == 1 && cfg.filter_hashes == 2);
    CHECK(cfg.hidden_filter_buckets == 0 && cfg.hidden_filter_counter_bits == 4 && !dgc::non_inclusive(cfg));
    std::ifstream input("workloads/tests/producer-consumer-v1.trace");
    CHECK(input.is_open());
    const auto rows = dgc::parse_trace(input, cfg);
    CHECK(rows.size() == 7);
    CHECK(rows[0].op == dgc::Op::Write && rows[0].agent == 0);
    CHECK(rows[0].address == 0x1000 && rows[0].size == 8);
    CHECK(rows[0].value == 0x1122334455667788ULL && !rows[0].peer);
    CHECK(rows[2].op == dgc::Op::Handoff && rows[2].peer == 1);
    CHECK(rows[2].size == 64 && !rows[2].value);
    CHECK(rows[6].seq == 6 && rows[6].op == dgc::Op::Read);
    CHECK(rows[6].value == 0x8877665544332211ULL);
}

void config_valid_forms() {
    std::string crlf = " \t# comment\r\n\t \r\n";
    for (const char c : config_text) crlf += c == '\n' ? "\r\n" : std::string(1, c);
    CHECK(config(crlf).memory_bytes == 65536);
    auto no_newline = config_text;
    no_newline.pop_back();
    CHECK(config(no_newline).seed == 0);
    CHECK(config(changed("seed", "   4294967295")).seed == 4294967295U);
    for (const auto& pair : std::vector<std::pair<std::string, dgc::Mode>>{
             {"line", dgc::Mode::Line}, {"region", dgc::Mode::Region},
             {"dual", dgc::Mode::Dual}, {"software", dgc::Mode::Software}, {"broadcast", dgc::Mode::Broadcast}})
        CHECK(config(changed("mode", pair.first)).mode == pair.second);
    CHECK(config(changed("read_grant", "shared")).read_grant == dgc::ReadGrant::Shared);
    CHECK(config(changed("read_grant", "exclusive")).read_grant == dgc::ReadGrant::Exclusive);
    CHECK(config(changed("memory_bytes", "2147483648")).memory_bytes == 2147483648ULL);
    CHECK(config(changed("directory_line_ways", "1", changed("directory_line_entries", "1")))
              .directory_line_entries == 1);
    const auto three = changed("cache_ways", "3", changed("cpu_cache_lines", "3", changed("accel_cache_lines", "3")));
    CHECK(config(three).cpu_cache_lines == 3 && config(three).cache_ways == 3);
    const auto max = std::to_string(std::numeric_limits<std::uint64_t>::max());
    CHECK(config(changed("cache_ways", max, changed("cpu_cache_lines", max, changed("accel_cache_lines", max))))
              .cpu_cache_lines == std::numeric_limits<std::uint64_t>::max());

    // Values the parser accepts beyond what the model runs.
    auto cfg = config(changed("cpu_agents", "16", changed("agent_count", "16")));
    CHECK(cfg.agent_count == 16 && cfg.cpu_agents == 16);
    cfg = config(changed("accel_cache_lines", "16", changed("cache_ways", "2")));
    CHECK(cfg.cpu_cache_lines == 8 && cfg.accel_cache_lines == 16 && cfg.cache_ways == 2);
    cfg = config(changed("directory_line_ways", "1", changed("directory_region_ways", "2")));
    CHECK(cfg.directory_line_ways == 1 && cfg.directory_region_ways == 2);
    // Non-power-of-two sets are allowed: 12 entries, 4 ways, 3 sets.
    CHECK(config(changed("directory_line_ways", "4", changed("directory_line_entries", "12")))
              .directory_line_entries == 12);
    CHECK(config(changed("replacement", "tree_plru")).replacement == dgc::Replacement::TreePlru);
    CHECK(config(changed("dirty_transfer", "forward")).dirty_transfer == dgc::DirtyTransfer::Forward);
    CHECK(config(changed("upgrade_grant", "permission")).upgrade_grant == dgc::UpgradeGrant::Permission);
    CHECK(config(changed("clean_eviction", "silent")).clean_eviction == dgc::CleanEviction::Silent);
    // The owner bypass fields: off (0 entries) is valid with any ways; a table
    // is a multiple of its ways, also in line mode and with sectored entries,
    // where it is inactive. Dual mode runs it as the owner bypass, coarse region
    // mode as the region buffer.
    cfg = config(changed("owner_bypass_ways", "4", changed("owner_bypass_entries", "12")));
    CHECK(cfg.owner_bypass_entries == 12 && cfg.owner_bypass_ways == 4 && !dgc::owner_bypass(cfg) &&
          !dgc::region_buffer(cfg));
    cfg = config(changed("mode", "dual", changed("owner_bypass_entries", "1")));
    CHECK(dgc::owner_bypass(cfg) && !dgc::region_buffer(cfg));
    CHECK(!dgc::owner_bypass(config(changed("mode", "dual", changed("owner_bypass_ways", "3")))));
    cfg = config(changed("mode", "region", changed("owner_bypass_entries", "1")));
    CHECK(dgc::region_buffer(cfg) && !dgc::owner_bypass(cfg));
    CHECK(!dgc::region_buffer(config(changed("mode", "region", changed("owner_bypass_ways", "3")))));
    CHECK(!dgc::region_buffer(
        config(changed("mode", "region", changed("region_entry", "sectored", changed("owner_bypass_entries", "1"))))));
    // region_entry is inactive outside region mode, but still parsed.
    cfg = config(changed("region_entry", "sectored"));
    CHECK(cfg.region_entry == dgc::RegionEntryFormat::Sectored && !dgc::sectored_region(cfg));
    CHECK(dgc::sectored_region(config(changed("mode", "region", changed("region_entry", "sectored")))));
    // The dual variant fields are inactive outside dual mode, but still parsed;
    // the pool needs two ways only when it is on.
    cfg = config(changed("dual_merge", "lazy", changed("dual_pool_ways", "4", changed("dual_pool_entries", "8"))));
    CHECK(cfg.dual_merge == dgc::DualMerge::Lazy && cfg.dual_pool_entries == 8 && cfg.dual_pool_ways == 4);
    CHECK(!dgc::lazy_merge(cfg) && !dgc::dual_pool(cfg));
    cfg = config(changed("mode", "dual", changed("dual_merge", "lazy", changed("dual_pool_ways", "2",
                                                                                 changed("dual_pool_entries", "2")))));
    CHECK(dgc::lazy_merge(cfg) && dgc::dual_pool(cfg));
    CHECK(config(changed("dual_pool_ways", "3")).dual_pool_entries == 0);
    // region_fill runs only in coarse region mode; line, software and sectored
    // configs accept it inactive.
    for (const auto* mode : {"line", "software"}) {
        cfg = config(changed("mode", mode, changed("region_fill", "region")));
        CHECK(cfg.region_fill == dgc::RegionFill::Region && !dgc::region_fill(cfg));
    }
    CHECK(dgc::region_fill(config(changed("mode", "region", changed("region_fill", "region")))));
    CHECK(!dgc::region_fill(
        config(changed("mode", "region", changed("region_entry", "sectored", changed("region_fill", "region"))))));
    // The resync runs only in dual mode with the owner bypass; elsewhere it is
    // inactive but parsed. The period and hash count take their whole ranges.
    for (const auto* mode : {"line", "region", "dual", "software"}) {
        cfg = config(changed("mode", mode, changed("bypass_resync", "held_mask")));
        CHECK(cfg.bypass_resync == dgc::BypassResync::HeldMask && !dgc::bypass_resync(cfg));
    }
    CHECK(dgc::bypass_resync(
        config(changed("mode", "dual", changed("owner_bypass_entries", "1", changed("bypass_resync", "held_mask"))))));
    // The recently-split filter likewise, at every valid size.
    for (const auto* bits : {"1", "8", "16777216"})
        for (const auto* mode : {"line", "region", "dual", "software"}) {
            cfg = config(changed("mode", mode, changed("split_filter_bits", bits)));
            CHECK(cfg.split_filter_bits == std::stoull(bits) && !dgc::split_filter(cfg));
        }
    CHECK(dgc::split_filter(
        config(changed("mode", "dual", changed("owner_bypass_entries", "1", changed("split_filter_bits", "8"))))));
    // The bypassed-line filter likewise.
    for (const auto* bits : {"1", "8", "16777216"})
        for (const auto* mode : {"line", "region", "dual", "software"}) {
            cfg = config(changed("mode", mode, changed("bypass_filter_bits", bits)));
            CHECK(cfg.bypass_filter_bits == std::stoull(bits) && !dgc::bypass_filter(cfg));
        }
    CHECK(dgc::bypass_filter(
        config(changed("mode", "dual", changed("owner_bypass_entries", "1", changed("bypass_filter_bits", "8"))))));
    CHECK(config(changed("split_filter_period", "4294967295")).split_filter_period == 4294967295U);
    CHECK(config(changed("filter_hashes", "1")).filter_hashes == 1);
    // The non-inclusive filter runs in line and dual mode; region and software
    // modes parse it inactive and check nothing else against it, so silent and
    // the region buffer pass there. Line mode accepts the inactive owner bypass
    // and region fill fields.
    for (const auto* buckets : {"1", "64", "65536"})
        for (const auto* bits : {"1", "8"}) {
            for (const auto* mode : {"line", "dual"}) {
                cfg = config(changed("mode", mode, changed("hidden_filter_buckets", buckets,
                                                           changed("hidden_filter_counter_bits", bits))));
                CHECK(cfg.hidden_filter_buckets == std::stoull(buckets) &&
                      cfg.hidden_filter_counter_bits == std::stoull(bits) && dgc::non_inclusive(cfg));
            }
            for (const auto* mode : {"region", "software"})
                CHECK(!dgc::non_inclusive(config(changed("mode", mode, changed("clean_eviction", "silent",
                    changed("owner_bypass_entries", "1", changed("hidden_filter_buckets", buckets,
                        changed("hidden_filter_counter_bits", bits))))))));
        }
    CHECK(!dgc::non_inclusive(config(changed("mode", "region", changed("region_entry", "sectored",
        changed("clean_eviction", "silent", changed("hidden_filter_buckets", "4")))))));
    cfg = config(changed("owner_bypass_entries", "1", changed("region_fill", "region",
                                                              changed("hidden_filter_buckets", "4"))));
    CHECK(dgc::non_inclusive(cfg) && cfg.owner_bypass_entries == 1 && cfg.region_fill == dgc::RegionFill::Region);
    // accel_cache_lines is still validated when every agent is a CPU.
    rejects([] { config(changed("accel_cache_lines", "0", changed("cpu_agents", "2"))); }, "accel_cache_lines");
}

void config_lexical_rejections() {
    for (const auto& value : {"00", "01", "+1", "-1", "0x1", "1_000", "1e2",
                              "1.0", "'1'", "\"1\"", "[1]", "{a: 1}", "&x 1",
                              "*x", "!!int 1", "1 # inline", "1 ", "", "1\t",
                              "yes", "no", "on", "off", "true", "false", "null", "y", "n",
                              "18446744073709551616"})
        rejects([&] { config(changed("seed", value)); }, "seed");
    for (const auto& prefix : {"---\n", " seed: 0\n", "seed:\t0\n", "seed:0\n",
                               "Seed: 0\n", "- seed: 0\n", "seed : 0\n"})
        rejects([&] { config(std::string(prefix) + config_text); }, "line 1");
    rejects([] { config(config_text + "unknown: 1\n"); }, "unknown");
    rejects([] { config(config_text + "seed: 0\n"); }, "duplicate");
    rejects([] { config(config_text.substr(0, config_text.find("seed:"))); }, "seed");
    rejects([] {
        auto text = config_text;
        text.erase(text.find("read_grant: shared\n"), 19);
        config(text);
    }, "missing field read_grant");
    rejects([] { config(""); }, "missing");
    rejects([] { config(changed("mode", "1")); }, "mode");
    rejects([] { config(changed("line_bytes", "line")); }, "line_bytes");
    rejects([] { config(changed("seed", std::string("0\0", 2))); }, "seed");
    rejects([] { config(changed("seed", "0\r0")); }, "seed");
}

void config_semantic_rejections() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"mode", "other"}, {"read_grant", "other"}, {"read_grant", "1"}, {"read_grant", "Exclusive"},
        {"seed", "4294967296"},
        {"memory_bytes", "0"}, {"memory_bytes", "65535"}, {"memory_bytes", "4294967296"},
        {"memory_bytes", "128"}, {"line_bytes", "0"}, {"line_bytes", "4"},
        {"line_bytes", "24"}, {"line_bytes", "131072"}, {"region_lines", "0"},
        {"region_lines", "3"}, {"region_lines", "2048"},
        {"region_lines", "9223372036854775808"},
        {"agent_count", "0"}, {"agent_count", "1"}, {"agent_count", "17"}, {"agent_count", "4294967298"},
        {"cpu_agents", "0"}, {"cpu_agents", "3"}, {"cpu_cache_lines", "0"}, {"accel_cache_lines", "0"},
        {"accel_cache_lines", "12"}, {"cache_ways", "0"}, {"cache_ways", "3"}, {"cache_ways", "16"},
        {"directory_line_entries", "0"}, {"directory_line_entries", "24"},
        {"directory_line_ways", "0"}, {"directory_line_ways", "5"},
        {"directory_region_entries", "0"}, {"directory_region_entries", "6"},
        {"directory_region_ways", "0"}, {"directory_region_ways", "3"},
        {"replacement", "lru"}, {"replacement", "1"}, {"dirty_transfer", "other"},
        {"upgrade_grant", "other"}, {"clean_eviction", "other"}, {"owner_bypass_ways", "0"},
        {"owner_bypass_entries", "word"}, {"region_entry", "other"}, {"region_entry", "1"},
        {"dual_merge", "eager"}, {"dual_merge", "0"}, {"dual_pool_entries", "none"}, {"dual_pool_ways", "0"},
        {"region_fill", "line"}, {"region_fill", "1"}, {"bypass_resync", "sweep"}, {"bypass_resync", "0"},
        {"bypass_filter_bits", "3"}, {"bypass_filter_bits", "33554432"}, {"bypass_filter_bits", "none"},
        {"split_filter_bits", "12"}, {"split_filter_bits", "33554432"}, {"split_filter_period", "0"},
        {"split_filter_period", "4294967296"}, {"filter_hashes", "0"}, {"filter_hashes", "3"},
        {"filter_hashes", "two"}, {"hidden_filter_buckets", "3"}, {"hidden_filter_buckets", "131072"},
        {"hidden_filter_buckets", "none"}, {"hidden_filter_counter_bits", "0"}, {"hidden_filter_counter_bits", "9"},
        {"hidden_filter_counter_bits", "four"}};
    for (const auto& item : cases)
        rejects([&] { config(changed(item.first, item.second)); }, item.first);
    // Both filter fields are validated in every mode, active or not.
    for (const auto* mode : {"region", "software"}) {
        rejects([&] { config(changed("mode", mode, changed("hidden_filter_buckets", "3"))); }, "hidden_filter_buckets");
        rejects([&] { config(changed("mode", mode, changed("hidden_filter_counter_bits", "9"))); },
                "hidden_filter_counter_bits");
    }
    rejects([] { config(changed("hidden_filter_counter_bits", "0", changed("hidden_filter_buckets", "0"))); },
            "hidden_filter_counter_bits");
    // With the filter on, line and dual mode need notify; dual mode also needs
    // the owner bypass and the region fill off, each named (the fill by 0014's rule).
    for (const auto* mode : {"line", "dual"})
        rejects([&] { config(changed("mode", mode, changed("clean_eviction", "silent",
                                                           changed("hidden_filter_buckets", "4")))); },
                "clean_eviction: silent is rejected with the non-inclusive filter");
    // The probe filters need the owner bypass, so each is rejected with it; with
    // a zero table they are inactive and pass.
    const auto bypass_on = changed("mode", "dual", changed("hidden_filter_buckets", "4"));
    for (const auto& probe_filter : std::vector<std::pair<std::string, std::string>>{
             {"seed", "0"}, {"bypass_resync", "held_mask"}, {"bypass_filter_bits", "8"}, {"split_filter_bits", "8"}}) {
        const auto text = changed(probe_filter.first, probe_filter.second, bypass_on);
        CHECK(dgc::non_inclusive(config(text)));
        rejects([&] { config(changed("owner_bypass_entries", "1", text)); },
                "owner_bypass_entries: the owner bypass is rejected with the non-inclusive filter");
    }
    rejects([] { config(changed("mode", "dual", changed("region_fill", "region",
                                                        changed("hidden_filter_buckets", "4")))); },
            "region_fill: region is not specified in dual mode");
    // Dual-mode fill is not specified yet (decision 0014 row 6).
    rejects([] { config(changed("mode", "dual", changed("region_fill", "region"))); },
            "region_fill: region is not specified in dual mode");
    rejects([] { config(changed("owner_bypass_entries", "3", changed("owner_bypass_ways", "2"))); },
            "owner_bypass_entries: must be a multiple of owner_bypass_ways");
    rejects([] { config(changed("dual_pool_entries", "6", changed("dual_pool_ways", "4"))); },
            "dual_pool_entries: must be a multiple of dual_pool_ways");
    rejects([] { config(changed("dual_pool_entries", "4")); }, "dual_pool_ways: must be at least 2");
    // workloads/tests/README.md, Hashed pool index (Rejected and accepted
    // settings), on default.yml's values with mode: dual: hash needs a
    // power-of-two set count only where the pool is on.
    rejects([] { config(changed("dual_pool_index", "other")); }, "dual_pool_index: expected modulo or hash");
    rejects([] { config(changed("dual_pool_index", "1")); }, "dual_pool_index");
    const auto pool_index = [](const char* entries, const char* ways, const char* index, const char* mode = "dual") {
        return config(changed("mode", mode, changed("dual_pool_entries", entries,
                                                    changed("dual_pool_ways", ways, changed("dual_pool_index", index)))));
    };
    for (const auto& rejected : std::vector<std::pair<const char*, const char*>>{{"6", "2"}, {"12", "4"}, {"24", "2"}})
        rejects([&] { pool_index(rejected.first, rejected.second, "hash"); },
                "dual_pool_index: hash needs a power-of-two set count");
    CHECK(pool_index("6", "2", "modulo").dual_pool_index == dgc::PoolIndex::Modulo);
    CHECK(dgc::directory_index(pool_index("8", "2", "hash")) == dgc::PoolIndex::Hash);
    CHECK(dgc::directory_index(pool_index("2", "2", "hash")) == dgc::PoolIndex::Hash);
    for (const auto& inactive : {pool_index("0", "1", "hash"), pool_index("6", "2", "hash", "line")})
        CHECK(inactive.dual_pool_index == dgc::PoolIndex::Hash &&
              dgc::directory_index(inactive) == dgc::PoolIndex::Modulo);
    // workloads/tests/README.md, Region victim probe (Settings), on dual-default.yml
    // (this text with mode: dual): region is rejected with the owner bypass only
    // in dual mode, where the option is active.
    rejects([] { config(changed("region_victim_probe", "other")); }, "region_victim_probe: expected per_line or region");
    // bypass is owner_bypass_entries and owner_bypass_ways; pool, dual_pool_entries 4 and dual_pool_ways 2.
    const auto victim_probe = [](const char* value, const char* mode, const char* bypass, bool pool = false) {
        auto text = changed("owner_bypass_entries", bypass,
                            changed("owner_bypass_ways", bypass == std::string("0") ? "1" : bypass));
        if (pool) text = changed("dual_pool_entries", "4", changed("dual_pool_ways", "2", text));
        return config(changed("region_victim_probe", value, changed("mode", mode, text)));
    };
    rejects([&] { victim_probe("region", "dual", "4"); }, "region_victim_probe: region is rejected with the owner bypass");
    CHECK(victim_probe("per_line", "dual", "4").region_victim_probe == dgc::RegionVictimProbe::PerLine);
    CHECK(dgc::region_victim_probe(victim_probe("region", "dual", "0")));
    CHECK(dgc::region_victim_probe(victim_probe("region", "dual", "0", true)));
    for (const auto& inactive : {victim_probe("region", "line", "0"), victim_probe("region", "region", "0"),
                                 victim_probe("region", "region", "4")})
        CHECK(inactive.region_victim_probe == dgc::RegionVictimProbe::Region && !dgc::region_victim_probe(inactive));
    // tree_plru needs power-of-two ways in every cache and table, active or not.
    for (const auto& ways : {"cache_ways", "directory_line_ways", "directory_region_ways", "owner_bypass_ways",
                             "dual_pool_ways"}) {
        const std::string entries = ways == std::string("cache_ways") ? "cpu_cache_lines" :
            ways == std::string("directory_line_ways") ? "directory_line_entries" :
            ways == std::string("directory_region_ways") ? "directory_region_entries" :
            ways == std::string("owner_bypass_ways") ? "owner_bypass_entries" : "dual_pool_entries";
        auto text = changed(entries, "6", changed(ways, "3"));
        if (entries == "cpu_cache_lines") text = changed("accel_cache_lines", "6", text);
        CHECK(config(text).replacement == dgc::Replacement::RoundRobin);
        rejects([&] { config(changed("replacement", "tree_plru", text)); }, ways);
    }
    auto cfg = config();
    cfg.mode = static_cast<dgc::Mode>(99);
    rejects([&] { dgc::validate_config(cfg); }, "mode");
    cfg = config();
    cfg.read_grant = static_cast<dgc::ReadGrant>(99);
    rejects([&] { dgc::validate_config(cfg); }, "read_grant");
    cfg = config();
    cfg.replacement = static_cast<dgc::Replacement>(99);
    rejects([&] { dgc::validate_config(cfg); }, "replacement");
    cfg = config();
    cfg.dirty_transfer = static_cast<dgc::DirtyTransfer>(99);
    rejects([&] { dgc::validate_config(cfg); }, "dirty_transfer");
    cfg = config();
    cfg.upgrade_grant = static_cast<dgc::UpgradeGrant>(99);
    rejects([&] { dgc::validate_config(cfg); }, "upgrade_grant");
    cfg = config();
    cfg.clean_eviction = static_cast<dgc::CleanEviction>(99);
    rejects([&] { dgc::validate_config(cfg); }, "clean_eviction");
    cfg = config();
    cfg.region_entry = static_cast<dgc::RegionEntryFormat>(99);
    rejects([&] { dgc::validate_config(cfg); }, "region_entry");
    cfg = config();
    cfg.dual_merge = static_cast<dgc::DualMerge>(99);
    rejects([&] { dgc::validate_config(cfg); }, "dual_merge");
    cfg = config();
    cfg.region_fill = static_cast<dgc::RegionFill>(99);
    rejects([&] { dgc::validate_config(cfg); }, "region_fill");
    cfg = config();
    cfg.bypass_resync = static_cast<dgc::BypassResync>(99);
    rejects([&] { dgc::validate_config(cfg); }, "bypass_resync");
    cfg = config();
    cfg.mode = dgc::Mode::Dual;
    cfg.region_fill = dgc::RegionFill::Region;
    rejects([&] { dgc::validate_config(cfg); }, "region_fill: region is not specified in dual mode");
}

// workloads/tests/README.md, Broadcast mode (Settings), on its broadcast config:
// each directory option is an input error naming the first field changed,
// though the same text is valid in line mode; the active fields and the
// inactive directory sizes take any valid value.
void broadcast_settings() {
    const auto base = changed("mode", "broadcast", changed("agent_count", "3", changed("cpu_cache_lines", "1",
        changed("accel_cache_lines", "1", changed("cache_ways", "1")))));
    using Fields = std::vector<std::pair<std::string, std::string>>;
    const auto with = [&](const Fields& fields) {
        auto text = base;
        for (const auto& field : fields) text = changed(field.first, field.second, text);
        return text;
    };
    const std::vector<Fields> rejected{
        {{"owner_bypass_entries", "4"}, {"owner_bypass_ways", "4"}}, {{"region_entry", "sectored"}},
        {{"dual_merge", "lazy"}}, {{"dual_pool_entries", "4"}, {"dual_pool_ways", "2"}},
        {{"region_victim_probe", "region"}}, {{"region_fill", "region"}}, {{"bypass_resync", "held_mask"}},
        {{"bypass_filter_bits", "8"}}, {{"split_filter_bits", "8"}}, {{"hidden_filter_buckets", "4"}}};
    for (const auto& fields : rejected) {
        const auto text = with(fields);
        rejects([&] { config(text); }, fields.front().first + ": rejected in broadcast mode");
        CHECK(config(changed("mode", "line", text)).mode == dgc::Mode::Line);
    }
    const std::vector<Fields> accepted{
        {}, {{"clean_eviction", "silent"}}, {{"dual_pool_index", "hash"}}, {{"region_lines", "8"}},
        {{"region_lines", "16"}},
        {{"directory_line_entries", "1"}, {"directory_line_ways", "1"}, {"directory_region_entries", "6"},
         {"directory_region_ways", "3"}},
        {{"read_grant", "exclusive"}}, {{"dirty_transfer", "forward"}}, {{"upgrade_grant", "permission"}},
        {{"read_grant", "exclusive"}, {"dirty_transfer", "forward"}, {"upgrade_grant", "permission"}},
        {{"replacement", "tree_plru"}}};
    for (const auto& fields : accepted) CHECK(config(with(fields)).mode == dgc::Mode::Broadcast);
}

void encoding_and_line_endings() {
    CHECK(config("# ASCII comment ~!\t\n" + config_text).seed == 0);
    // Configs are ASCII-only, so valid UTF-8 is rejected like invalid bytes,
    // DEL, and control characters.
    for (const auto& prefix : {u8"# UTF-8: café € 🙂\n", "# \xc0\x80\n", "# \x80\n", "# \xc2\n",
                               "# \xff\n", "# \x7f\n", "# \x01\n", "# \rbroken\n"})
        rejects([&] { config(std::string(prefix) + config_text); }, "line 1: expected ASCII text");
    // YAML treats NEL/LS/PS as newlines, which could hide keys from this parser.
    for (const auto& prefix : {u8"# comment\u0085seed: 123\n", u8"# comment\u2028seed: 123\n",
                               u8"# comment\u2029seed: 123\n", u8"# \u0080\n",
                               u8"# \u009f\n", u8"# \ufffe\n", u8"# \uffff\n"})
        rejects([&] { config(std::string(prefix) + config_text); }, "line 1");
    auto lone_cr = config_text;
    lone_cr.back() = '\r';
    rejects([&] { config(lone_cr); }, "line 35"); // seed, the last of the 35 fields
    rejects([] { trace("DGTRACE 1\r"); }, "line 1");
    rejects([] { trace(u8"# café\nDGTRACE 1\n"); }, "line 1");
}

void trace_valid_forms() {
    CHECK(trace("# comment\r\n \t\r\nDGTRACE 1\r\n").empty());
    const auto rows = trace("DGTRACE 1\r\n"
        " 000 00 READ 0x00 01 - -\r\n"
        "01\t1\tWRITE\t0x02\t02\t0xAbCd\t-\r\n"
        "2 0 READ 0x04 4 0xFFFFFFFF -\n"
        "3 1 WRITE 0x08 8 0xffffffffffffffff -\n"
        "4 0 HANDOFF 0x0 256 - 01");
    CHECK(rows.size() == 5);
    CHECK(rows[0].seq == 0 && rows[0].size == 1 && !rows[0].value);
    CHECK(rows[1].value == 0xabcd && rows[1].size == 2);
    CHECK(rows[2].value == 0xffffffffULL);
    CHECK(rows[3].value == std::numeric_limits<std::uint64_t>::max());
    CHECK(rows[4].size == 256 && rows[4].peer == 1);
    CHECK(trace("DGTRACE 1\n0 0 READ 0xfff8 8 - -\n").size() == 1);
    auto cfg = config(changed("memory_bytes", "2147483648"));
    const auto edge = trace("DGTRACE 1\n0 0 READ 0x7ffffff8 8 - -\n"
                            "1 0 HANDOFF 0x0 2147483648 - 1\n", cfg);
    CHECK(edge[1].size == 2147483648ULL);
    cfg.line_bytes = 2147483648ULL;
    cfg.region_lines = 1;
    CHECK(trace("DGTRACE 1\n0 0 HANDOFF 0x0 2147483648 - 1\n", cfg).size() == 1);

    // Agent and peer IDs run to agent_count - 1.
    const auto four = config(changed("agent_count", "4"));
    const auto wide = trace("DGTRACE 1\n0 3 READ 0x0 1 - -\n1 2 HANDOFF 0x0 64 - 3\n", four);
    CHECK(wide[0].agent == 3 && wide[1].agent == 2 && wide[1].peer == 3);
    rejects([&] { trace("DGTRACE 1\n0 4 READ 0x0 1 - -\n", four); }, "agent");
    rejects([&] { trace("DGTRACE 1\n0 0 HANDOFF 0x0 64 - 4\n", four); }, "peer");
}

void trace_header_rejections() {
    for (const auto& header : {"", "# only comments\n", "DGTRACE 2\n", "DGTRACE 01\n",
                               " DGTRACE 1\n", "DGTRACE\t1\n", "DGTRACE 1 \n",
                               "DGTRACE 1 # inline\n", "dgtrace 1\n"})
        rejects([&] { trace(header); }, "header");
    rejects([] { trace("DGTRACE 1\nDGTRACE 1\n"); }, "line 2");
}

void trace_record_rejections() {
    const std::vector<std::string> cases{
        "0 0 READ 0x0 1 -", "0 0 READ 0x0 1 - - extra", "0 0 READ 0x0 1 - - # x",
        "0 0 read 0x0 1 - -", "0 0 FETCH 0x0 1 - -", "1 0 READ 0x0 1 - -",
        "4294967296 0 READ 0x0 1 - -", "+0 0 READ 0x0 1 - -", "0_0 0 READ 0x0 1 - -",
        "0 -1 READ 0x0 1 - -", "0 2 READ 0x0 1 - -", "0 4294967296 READ 0x0 1 - -",
        "0 0 READ 0X0 1 - -", "0 0 READ 0x 1 - -", "0 0 READ 0xG 1 - -",
        "0 0 READ 0 1 - -", "0 0 READ -0x1 1 - -", "0 0 READ 0x10000000000000000 1 - -",
        "0 0 READ 0x10000 1 - -", "0 0 READ 0xffffffffffffffff 8 - -",
        "0 0 READ 0x0 0 - -", "0 0 READ 0x0 3 - -", "0 0 READ 0x0 16 - -",
        "0 0 READ 0x0 +1 - -", "0 0 READ 0x0 0x1 - -",
        "0 0 READ 0x0 18446744073709551616 - -", "0 0 READ 0x1 2 - -",
        "0 0 READ 0x3f 2 - -", "0 0 READ 0x0 1 0x100 -",
        "0 0 WRITE 0x0 2 0x10000 -", "0 0 WRITE 0x0 4 0x100000000 -",
        "0 0 WRITE 0x0 8 0x10000000000000000 -", "0 0 WRITE 0x0 1 - -",
        "0 0 WRITE 0x0 1 255 -", "0 0 READ 0x0 1 - 1",
        "0 0 HANDOFF 0x0 64 - -", "0 0 HANDOFF 0x0 64 - 0",
        "0 0 HANDOFF 0x0 64 - 2", "0 0 HANDOFF 0x0 64 - 4294967296",
        "0 0 HANDOFF 0x0 64 0x0 1", "0 0 HANDOFF 0x1 64 - 1",
        "0 0 HANDOFF 0x0 63 - 1", "0 0 HANDOFF 0x0 0 - 1",
        "0 0 HANDOFF 0xffc0 128 - 1", "0 0 HANDOFF 0x40 18446744073709551552 - 1",
        "0 0 READ 0x0 1 - -\rjunk", "0 0 READ\v0x0 1 - -"};
    for (const auto& row : cases)
        rejects([&] { trace("DGTRACE 1\n" + row + "\n"); }, "line 2");
    rejects([] { trace(std::string("DGTRACE 1\n0 0 READ 0x0 1 - -") + '\0'); }, "line 2");
    rejects([] { trace("DGTRACE 1\n0 0 READ 0x0 1 - -\n0 0 READ 0x0 1 - -\n"); }, "line 3");
    rejects([] { trace("DGTRACE 1\n0 0 READ 0x0 1 - -\n2 0 READ 0x0 1 - -\n"); }, "line 3");
}

void complete_input_and_io_errors() {
    std::vector<dgc::TraceRecord> returned;
    rejects([&] { returned = trace("DGTRACE 1\n0 0 WRITE 0x0 8 0x1 -\n"
                                   "1 0 READ 0x0 8 - -\n2 0 BAD 0x0 8 - -\n"); }, "line 4");
    CHECK(returned.empty());
    std::istringstream bad_config(config_text);
    bad_config.setstate(std::ios::badbit);
    rejects([&] { dgc::parse_config(bad_config); }, "I/O");
    std::istringstream bad_trace("DGTRACE 1\n");
    bad_trace.setstate(std::ios::badbit);
    rejects([&] { dgc::parse_trace(bad_trace, config()); }, "I/O");
    // A real stream fault after otherwise valid input must not look like EOF.
    class FailingBuffer : public std::streambuf {
    public:
        explicit FailingBuffer(std::string bytes) : bytes_(std::move(bytes)) {
            setg(bytes_.data(), bytes_.data(), bytes_.data() + bytes_.size());
        }
    private:
        int_type underflow() override { throw std::runtime_error("injected read fault"); }
        std::string bytes_;
    };
    FailingBuffer cfg_buffer(config_text);
    std::istream cfg_fault(&cfg_buffer);
    rejects([&] { dgc::parse_config(cfg_fault); }, "I/O");
    FailingBuffer trace_buffer("DGTRACE 1\n0 0 READ 0x0 1 - -\n");
    std::istream trace_fault(&trace_buffer);
    rejects([&] { dgc::parse_trace(trace_fault, config()); }, "I/O");
    auto cfg = config();
    auto row = trace("DGTRACE 1\n0 0 READ 0x0 1 - -\n")[0];
    row.op = static_cast<dgc::Op>(99);
    rejects([&] { dgc::validate_record(row, cfg); }, "op");
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"handoff", handoff_parsing}, {"config-valid", config_valid_forms},
        {"config-lexical", config_lexical_rejections}, {"config-semantic", config_semantic_rejections},
        {"broadcast-settings", broadcast_settings},
        {"encoding", encoding_and_line_endings},
        {"trace-valid", trace_valid_forms}, {"trace-header", trace_header_rejections},
        {"trace-records", trace_record_rejections}, {"complete-input", complete_input_and_io_errors}};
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
    std::cout << "parser tests: PASS (" << ran << " groups, " << checks << " checks)\n";
}
