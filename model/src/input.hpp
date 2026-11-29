#pragma once

#include "dgc/config.hpp"

#include <limits>
#include <string_view>

namespace dgc::input_detail {

inline bool digit(char c) { return c >= '0' && c <= '9'; }
inline bool lower(char c) { return c >= 'a' && c <= 'z'; }
inline bool space(char c) { return c == ' ' || c == '\t'; }

inline bool next_line(std::istream& input, std::string& line) {
    if (!std::getline(input, line)) {
        if (input.bad() || !input.eof()) throw InputError("I/O error reading input");
        return false;
    }
    // getline sets eofbit when the last line has no LF: a bare CR is not CRLF.
    if (!input.eof() && !line.empty() && line.back() == '\r') line.pop_back();
    return true;
}

inline bool ignored(const std::string& line) {
    const auto first = line.find_first_not_of(" \t");
    return first == std::string::npos || line[first] == '#';
}

// Printable ASCII and tabs only. Every other byte is rejected, so no line can
// hold a separator that another reader (YAML's NEL, LS, PS) treats as a line break.
inline void require_ascii_line(const std::string& line) {
    for (const unsigned char c : line)
        if ((c < 0x20 && c != '\t') || c > 0x7e) throw InputError("expected ASCII text with spaces/tabs");
}

// Avoid locale-sensitive conversions, accepted signs/suffixes, and overflow.
inline std::uint64_t number(std::string_view text, unsigned base,
                            const std::string& field,
                            std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max()) {
    if (base == 16) {
        if (text.substr(0, 2) != "0x") throw InputError(field + ": expected 0x hexadecimal");
        text.remove_prefix(2);
    }
    if (text.empty()) throw InputError(field + ": missing digits");
    std::uint64_t value = 0;
    for (const char c : text) {
        unsigned d;
        if (digit(c)) d = static_cast<unsigned>(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
        else if (base == 16 && c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10);
        else throw InputError(field + ": invalid numeric character");
        if (value > maximum / base || (value == maximum / base && d > maximum % base))
            throw InputError(field + ": integer overflow");
        value = value * base + d;
    }
    return value;
}

} // namespace dgc::input_detail
