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

inline void validate_utf8_line(const std::string& line) {
    for (std::size_t i = 0; i < line.size();) {
        const auto lead = static_cast<unsigned char>(line[i++]);
        if (lead < 0x80) {
            if ((lead < 0x20 && lead != '\t') || lead == 0x7f)
                throw InputError("invalid control character");
            continue;
        }
        unsigned tail;
        std::uint32_t codepoint, minimum;
        if (lead >= 0xc2 && lead <= 0xdf) {
            tail = 1; codepoint = lead & 0x1f; minimum = 0x80;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            tail = 2; codepoint = lead & 0x0f; minimum = 0x800;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            tail = 3; codepoint = lead & 0x07; minimum = 0x10000;
        } else throw InputError("invalid UTF-8");
        if (tail > line.size() - i) throw InputError("truncated UTF-8");
        while (tail-- != 0) {
            const auto next = static_cast<unsigned char>(line[i++]);
            if ((next & 0xc0) != 0x80) throw InputError("invalid UTF-8 continuation");
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if (codepoint < minimum || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff))
            throw InputError("invalid UTF-8 code point");
        // Keep comments valid for YAML readers, with LF/CRLF as the only
        // physical line endings. NEL/LS/PS could otherwise conceal another key.
        if (codepoint <= 0x9f || codepoint == 0x2028 || codepoint == 0x2029 ||
            codepoint == 0xfffe || codepoint == 0xffff)
            throw InputError("unsupported YAML control character or line separator");
    }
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
