// Test-local DPI-C function for pkg_check: the C++ enum values the SV enums
// must equal. Config fields come from the adapter (tb/dpi/dgc_dpi.cc).
#include "dgc/coherence_model.hpp"
#include "dgc/metrics.hpp"
#include "dgc/trace.hpp"

#include <cstdint>
#include <map>
#include <string>

namespace {

std::string last_error;

template<class E> std::uint64_t as_int(E v) { return static_cast<std::uint64_t>(v); }

} // namespace

// Returns 0 and the integer value of a C++ enum constant named Type::Value.
extern "C" int pkg_check_cpp_enum(const char* name, unsigned long long* value) {
    using dgc::BypassState;
    using dgc::CacheState;
    using dgc::Cause;
    using dgc::DirectoryState;
    using dgc::Op;
    const std::map<std::string, std::uint64_t> values{
        {"Op::Read", as_int(Op::Read)}, {"Op::Write", as_int(Op::Write)},
        {"Op::Handoff", as_int(Op::Handoff)},
        {"CacheState::I", as_int(CacheState::I)}, {"CacheState::S", as_int(CacheState::S)},
        {"CacheState::M", as_int(CacheState::M)},
        {"DirectoryState::U", as_int(DirectoryState::U)},
        {"DirectoryState::S", as_int(DirectoryState::S)},
        {"DirectoryState::M", as_int(DirectoryState::M)},
        {"Cause::Coherence", as_int(Cause::Coherence)},
        {"Cause::CacheReplacement", as_int(Cause::CacheReplacement)},
        {"Cause::DirectoryReplacement", as_int(Cause::DirectoryReplacement)},
        {"Cause::SplitReplacement", as_int(Cause::SplitReplacement)},
        {"BypassState::None", as_int(BypassState::None)},
        {"BypassState::Granted", as_int(BypassState::Granted)},
        {"BypassState::Revoked", as_int(BypassState::Revoked)}};
    const auto found = values.find(name);
    if (found == values.end()) {
        last_error = std::string("unknown name ") + name;
        return 1;
    }
    *value = found->second;
    return 0;
}

// The model's opcode names in Opcode order (the result's traffic_by_opcode keys), up to
// MemAck: the RTL package has no ReadNC, WriteNC, DataNC or AckNC, which are model only.
extern "C" int pkg_check_opcode_count() { return static_cast<int>(dgc::Opcode::MemAck) + 1; }

extern "C" const char* pkg_check_opcode_name(int index) {
    return dgc::opcode_names.at(static_cast<std::size_t>(index));
}

extern "C" const char* pkg_check_last_error() { return last_error.c_str(); }
