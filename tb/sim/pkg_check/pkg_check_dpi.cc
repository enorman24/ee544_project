// Test-local DPI-C function for pkg_check: the C++ enum values the SV enums
// must equal. Config fields come from the adapter (tb/dpi/dgc_dpi.cc).
#include "dgc/coherence_model.hpp"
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
    using dgc::CacheState;
    using dgc::DirectoryState;
    using dgc::Op;
    const std::map<std::string, std::uint64_t> values{
        {"Op::Read", as_int(Op::Read)}, {"Op::Write", as_int(Op::Write)},
        {"Op::Handoff", as_int(Op::Handoff)},
        {"CacheState::I", as_int(CacheState::I)}, {"CacheState::S", as_int(CacheState::S)},
        {"CacheState::M", as_int(CacheState::M)},
        {"DirectoryState::U", as_int(DirectoryState::U)},
        {"DirectoryState::S", as_int(DirectoryState::S)},
        {"DirectoryState::M", as_int(DirectoryState::M)}};
    const auto found = values.find(name);
    if (found == values.end()) {
        last_error = std::string("unknown name ") + name;
        return 1;
    }
    *value = found->second;
    return 0;
}

extern "C" const char* pkg_check_last_error() { return last_error.c_str(); }
